# Windows 现场助手 0.2

适用范围为已核实的单槽 XR1710G UBI 2.0 及 20261215-7c3da86a。与实验 A/B 引导独立。未上板，未在 Windows 真机运行。仅在本机旁使用。程序使用 Go 标准库和 Win32 COM。需要对应的 USB 串口驱动。

**权限边界**：1 只校验文件。2 可中断指定 U-Boot 的倒计时，匹配以太网 MAC 后发送 http_recovery，可能开启 DHCP。网页的选择镜像、上传和确认全由操作者完成。3 只在已进入本机 root 控制台并核对板型、CPU 口 MAC、运行版本、UBIFS 可写挂载与已安装 FIT 摘要后回填配置，成功确认后可选重启。4 核对固件、网络和无线文件。任何串口交互均需现场明确选择，不能当作纯接收监听器。无 BootROM 或原厂层写入功能。二级引导持久维修须在原有恢复页中人工确认。

备份通过 UART 明文分块传送，需可信、独占的物理连接。每块等回执，完整内容在 RAM 中验证，再使用平台 sysupgrade -r。没有自动擦除、格式化、覆盖引导或强制升级操作。回填不是原子操作，最终确认发出后若中断需先核实结果。恢复后重启并用独立终端检查配置和实际联网。

## 二级启动救援

5 只适用于本机已部署的 UBI 2.0。原厂 AXON 1.6 必须仍能交互。需串口和直连千兆 LAN。先在维护窗口核对电平、冷启动日志、备份与原厂环境，操作手册随本机私有包提供。禁止在原厂系统、其它布局或不同机型试用。现有二级启动时可能同步 factory，临时启动不能保证零写入。

按本机实际环境限制地址和启动参数。只提供一个校验过的镜像，固定 TFTP 读请求，核对长度及 RAM CRC32。原厂明确缺少 crc32 时逐字节回读已传镜像。核对成功后按[该版本的上游说明](https://github.com/naoki66/XR1710G-http-uboot/blob/ab7fd65100f1/README.md)从偏移 0x2100 的 FIT 临时启动。匹配二级版本与本机 MAC 后默认停在提示符，输入 SLOT 后再次确认写入范围才请求打开恢复页。网页仅选 uboot 目标。6 在正常 Linux 控制台核对二级有效区摘要。没有自动上传或写入原厂环境的命令。

## 复现

在本地私有目录放好该版 XR1710G-7c3da86a.itb 、匹配 slotSHA 的 xr1710g-chainloader-slot.bin 和设备自身 sysupgrade 导出的 settings.tar.gz，准备该设备 CPU 网口的小写 MAC。不要把这些文件、标识或构建的程序加入 Git。源码的空绑定默认拒绝操作。以下命令在 Linux ARM64 + Go 1.27.5 测试。DIR 为私有目录绝对路径，MAC 为现场独立核实的设备地址。

~~~sh
set -eu
test -n "$DIR" && test -n "$MAC"
hash() { sha256sum | cut -d' ' -f1; }
b="$DIR/settings.tar.gz"
flags="-X main.deviceMAC=$MAC -X main.configHash=$(hash < "$b")"
flags="$flags -X main.networkHash=$(tar xzOf "$b" etc/config/network | hash)"
flags="$flags -X main.wifiHash=$(tar xzOf "$b" etc/config/wireless | hash)"
XR_SLOT_TEST="$DIR" go test -count=1 ./...
XR_BUNDLE="$DIR" go test -count=1 -run '^TestBundle$' -ldflags "$(printf '%s' "$flags" | sed 's/main[.]/xr1710g\/recovery./g')"
GOOS=windows GOARCH=amd64 go vet .
CGO_ENABLED=0 GOOS=windows GOARCH=amd64 go build -trimpath -ldflags "-s -w $flags" -o "$DIR/XR1710G-Recovery.exe" .
~~~

测试使用 /usr/bin/busybox ash，亦可用 XR_BUSYBOX 和 XR_LOADER 指定目标架构 BusyBox 及 musl 加载器，依赖库放在加载器同目录。模拟器将回填替换成临时目录内复制，核对字节和错误帧拒绝，不调用真实升级。模拟不包含 Win32 驱动、真实串口时序、U-Boot 网页、写盘与重启。无 GitHub Release。
