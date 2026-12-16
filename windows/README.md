# XR1710G Windows 救援助手 1.0 RC1

仅供这台单槽 UBI 2.0 设备的所有者在现场使用。未通过真实 Windows 串口和板上写入验证。EXE 包含私密配置，不要上传。无 BootROM、原厂 Bootloader 或原厂环境修复功能。仅保留整机恢复和二级引导恢复两个入口，直接回车只校验本地包。

## 流程

1. 使用具备驱动的 USB-TTL 和隔离直连网卡。先确认板修、电平和针脚，仅接 GND、RX、TX，禁止 VCC。串口 115200 8N1。确认当前无读写作业。笔记本有线网卡静态 192.168.255.2/24，不填网关与 DNS，无需改动 AP 地址。不要连接生产网络或用另一台 PC 同时访问恢复页。
2. 双击运行，选 1 或 2。单一 COM 口自动选定，多个时手选。确认端口再输入 RESTORE，按提示正常上电。已知二级可启动时直接接管，万兆使用 GDM4/PHY5 的 LAN 侧，非 WAN。若二级无法接管，先确认是否正在运行 Linux 或串口连接有误。需要原厂救援时另加 192.168.1.10/24，使用隔离千兆 LAN、放行仅来自 192.168.1.1 的 UDP 69，确认停机后输入 RAM，按提示上电。只使用固定单文件 TFTP，不写原厂引导。
3. 通过二级版本、MAC、读取输出、长度和 CRC32 检查引导差异，差异须两次读取稳定。仅在已从原厂进入已验证 RAM 版本后才允许恢复二级，目标为 spi-nand0 的 0x600000、1 MiB。能正常接管但引导摘要不同会停下，避免误降级。模式 2 不上传 Linux 或配置，仅恢复或跳过二级后请求启动原系统。不能保证引导自身不执行 factory 同步。
4. 模式 1 继续检查系统。固件不同会要求 ERASE-UBI 单独确认。重建清除整个 UBI，包括其它卷和未备份数据。无法核实 UBI 2.0、读取报错、串口超时均不作为擦除依据。空卷、严重 UBI 损坏或不能进入已识别控制台时可能需要人工恢复。CRC32 是传输和差异检查，不提供签名认证。与备份不同不一定表示损坏。
5. 固件相同时跳过刷写，启动已有系统。在本机 Linux root 串口核对板型、MAC、版本、固件 SHA256 和 overlay，再核对配置归档中持久文件内容。排除一次性 uci-defaults，不比较权限、额外文件或运行时状态。有差异才通过串口分块回填并重启复核。配置会覆盖快照后的修改，UART 为明文，不能启用录屏或串口日志。需另行实测网络。
6. 上传前先核对串口服务器地址及网页标识。旧版自动模式不可达时，仅在未上传且直接接管二级时退出网页，临时设置 recovery_port=10g 后重新拉起。没有 saveenv。POST 不走代理、不跟随跳转、不重试。每次上传需接收串口完整字节数及写入完成记录，自动重启后回读。任何结果不明均保留供电并检查现场，不要盲目重试。

## Linux ARM64 离线构建

Go 1.27.5，标准库。复制 windows 目录到私有临时目录，准备 assets 目录，仅放 XR1710G-7c3da86a.itb、xr1710g-chainloader-slot.bin、settings.tar.gz。MAC 为已核实的小写 CPU 网口地址。运行命令前确认独立备份、归档来源和本机身份。输出 EXE 未签名，其中包含密码和设备私钥，存入加密磁盘。

~~~sh
set -eu
test -n "$MAC"
DIR="$PWD/assets"
hash() { sha256sum | cut -d' ' -f1; }
b="$DIR/settings.tar.gz"
flags="-X main.deviceMAC=$MAC -X main.configHash=$(hash < "$b")"
flags="$flags -X main.networkHash=$(tar xzOf "$b" etc/config/network | hash)"
flags="$flags -X main.wifiHash=$(tar xzOf "$b" etc/config/wireless | hash)"
XR_SLOT_TEST="$DIR" go test -count=1 ./...
XR_BUNDLE="$DIR" go test -count=1 -run 'TestBundle|TestPrivateFlow' -ldflags "$(printf '%s' "$flags" | sed 's/main[.]/xr1710g\/recovery./g')"
GOOS=windows GOARCH=amd64 go vet .
CGO_ENABLED=0 GOOS=windows GOARCH=amd64 go build -trimpath -ldflags "-s -w $flags" -o XR1710G-Rescue-1.0-RC1.exe .
~~~

模拟用 BusyBox ash，回填替换为临时目录复制，HTTP 使用内存模拟响应，TFTP 测试限制在回环。实机串口、网卡、HTTP 时序、断电及后续网络恢复仍需现场验证。[二级恢复接口](https://github.com/naoki66/XR1710G-http-uboot/blob/ab7fd65100f1/net/lwip/httpd_recovery.c)与[原厂引导流程参考](https://github.com/akorshun/xr1710g-backup-and-flash)。
