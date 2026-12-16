# XR1710G Windows 救援助手 1.0 RC3

请先读 [RC3 现场说明](RC3.md)。以下 RC2 章节仅记录历史兼容流程，不适用于新构建。RC3 专用程序不自动从旧版读取错误切换到清空 UBI 的流程。

## RC3 私有构建

在全新 Linux ARM64 工作目录，沿用根目录指定的固定 U-Boot 源码、工具链和原机 SLOT。DSD_SHA_FILE 是已核验的本机 2 MiB DSD 备份的单行小写 SHA-256，仅存放在私有目录。以下 SRC 指向本仓库 src。两次构建使用不同空目录。不要在同一构建目录混用不同引导目标。

~~~sh
make -f "$SRC/Makefile" RC3=1 DSD_SHA_FILE="$DSD_SHA_FILE" UB_TAR="$UB_TAR" SLOT="$SLOT" LOCALVERSION=-xr-rescue-rc3 xr10g-ram.fit.lab test-10g test-qdma parser-test
make -f "$SRC/Makefile" rc3-test F="$F" SLOT="$SLOT"
~~~

将 xr10g-ram.fit.lab 以 xr-rescue-rc3.fit 为名加入下文所列的三个私有 assets 文件。只在独立私有目录复制本仓库 windows 的 Go 源码和 go.mod，勿把资产放进 Git 工作区。沿用下文构建变量，在测试和构建前给 flags 追加以下值。专项测试正则增加 TestPrivateRC3，输出名改为 XR1710G-Rescue-1.0-RC3.exe。

~~~sh
flags="$flags -X main.rescueSHA=$(hash < "$DIR/xr-rescue-rc3.fit")"
~~~

专用 RAM 固件禁用持久环境加载和自动启动。应用先核对本机 MAC 和 xrguard，再临时选择单次写入目标。引导侧在擦除前重新核对 DSD、物理分区和上传文件摘要。二级写完先返回 RAM 控制台供回读，整机重建后才重启。只保留原版二级和单槽 Linux 为写入目标。私有 RAM 引导本身没有分区前缀，禁止刷写。

# RC2 历史记录

仅供这台单槽 UBI 2.0 设备的所有者在现场使用。未通过真实 Windows 串口和板上写入验证。EXE 包含私密配置，不要上传。无 BootROM、原厂 Bootloader 或原厂环境修复功能。仅保留整机恢复和二级引导恢复两个入口，直接回车只校验本地包。

## 流程

> 本机现场记录（2026-12-16）：从 MobaXterm 切换到工具时，仅关闭会话后曾读不到原厂 ver。停在空白 ECNT> 并关闭会话后，保持 AP 供电和板端接线不动，只拔插一次笔记本端的 CH340G USB 接头。等 Windows 重新识别，核对当前 COM 号，再运行工具。传输或写入期间不要拔插。原因尚未确认。

1. USB-TTL 需 3.3 V 逻辑电平，115200 8N1，只接 GND、RX、TX，不接 VCC。关闭 MobaXterm 的串口会话，避免独占冲突。只在现场操作。若正在上传或写入，请保持连接和供电，勿运行本程序。
2. 启动 EXE，选 1 整机或 2 仅二级。仅一个串口时自动选定，多端口手选。核对 COM 号。根据设备当前状态输入下列关键字。除 TEST 外还需输入 RESTORE 以确认启动恢复流程。

| 输入 | 状态与行为 |
| --- | --- |
| TEST | 本次现场首选。已停在空白 ECNT>，无未提交命令。串口发送原版二级至 RAM，校验后退出，不执行 bootm 或写闪存 |
| ECNT | 已停在空白 ECNT>。核对原厂参数后经 YMODEM 拉起原版二级，继续所选恢复流程 |
| COLD | 当前已关机。按提示上电，程序拦截 AXON 倒计时，走相同的 YMODEM 路径 |
| DIRECT | 当前已关机且二级正常。按提示上电，直接接管原版二级 |
| TFTP | 备用冷启动。隔离直连千兆 LAN，电脑另设 192.168.1.10/24，允许来自 192.168.1.1 的 UDP 69 |

TEST、ECNT、COLD 无需电脑另装传输工具。设备必须有可交互的 AXON 1.6，不能在已执行 loady、连续显示 C 时启动。等待约 2 分钟，勿切换串口。仅传输本机 908722 字节的原版二级，不传 A/B 实验版。预期 CRC32 为 b29093bc。失败请保留输出，不要盲发命令。若停在加载器接收状态，先等待超时返回完整提示符。实验通过后，若要自动恢复可在空白 ECNT> 重开并选 ECNT，程序会重新传输和复核。

**串口可独立完成 RAM 拉起。** 实际持久刷写二级或系统镜像仍使用原版 HTTP 接口，执行恢复前准备好隔离直连网卡 192.168.255.2/24，不设网关及 DNS，避开生产网络。有线优先 GDM4/PHY5 的万兆 LAN 而非 WAN。配置回填走串口。只有 TEST 保证不启动二级，其余模式启动二级时可能触发自身的 factory 同步。

3. 通过二级版本、MAC、读取输出、长度和 CRC32 检查引导差异，差异须两次读取稳定。仅在已从原厂进入已验证 RAM 版本后才允许恢复二级，目标为 spi-nand0 的 0x600000、1 MiB。能正常接管但引导摘要不同会停下，避免误降级。模式 2 不上传 Linux 或配置，仅恢复或跳过二级后请求启动原系统。不能保证引导自身不执行 factory 同步。
4. 模式 1 继续检查系统。固件不同会要求 ERASE-UBI 单独确认。重建清除整个 UBI，包括其它卷和未备份数据。无法核实 UBI 2.0、读取报错、串口超时均不作为擦除依据。空卷、严重 UBI 损坏或不能进入已识别控制台时可能需要人工恢复。CRC32 是传输和差异检查，不提供签名认证。与备份不同不一定表示损坏。
5. 固件相同时跳过刷写，启动已有系统。在本机 Linux root 串口核对板型、MAC、版本、固件 SHA256 和 overlay，再核对配置归档中持久文件内容。排除一次性 uci-defaults，不比较权限、额外文件或运行时状态。有差异才通过串口分块回填并重启复核。配置会覆盖快照后的修改，UART 为明文，不能启用录屏或串口日志。需另行实测网络。
6. 上传前先核对串口服务器地址及网页标识。旧版自动模式不可达时，仅在未上传时退出网页，临时设置 recovery_port=10g 后重新拉起。没有 saveenv。POST 不走代理、不跟随跳转、不重试。每次上传需接收串口完整字节数及写入完成记录，自动重启后回读。任何结果不明均保留供电并检查现场，不要盲目重试。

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


## RC2 离线验证

对照 [U-Boot v2014.04 接收实现](https://github.com/u-boot/u-boot/blob/v2014.04/common/xyzModem.c)，用本地管道连接其 C 接收器和 Go 发送器，传输完整 908722 字节，逐字节一致。头包后无第二个 C、双 ACK 结束握手和序号回绕已覆盖。模拟串口另测 NAK、取消、错板、错 CRC、TEST 停止与 ECNT 启动门槛。未在 Windows COM3 实测。不能由离线通过推断本机 AXON 时序或持久写入已验证。
