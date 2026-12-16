# XR1710G 万兆 WAN 串口诊断 1

只用于现场 RAM 试验。未上板，不能当作恢复固件。不要把诊断镜像上传到网页或写入任何分区。请先把 Windows 工具和本说明复制到笔记本本地，确保断网可用。保持原版救援工具另存。

## 现场流程

1. 只在可中断网络时操作。先确认串口能稳定双向通信。CH340G 只接 GND、RX、TX，115200 8N1，关闭流控。保留 Mac 到 AP 万兆 WAN 的直连，避免其他网络混入。
2. 现场正常重启，打断原厂第一级，确认停在空白 ECNT>。关闭占用串口的 MobaXterm。不要在 Linux 或社区 U-Boot> 运行传输。
3. Windows 打开 XR1710G-WAN-RAM.exe，输入实际 COM 号，再输入 RAM。仅在原厂环境匹配时传输，核验 888674 字节和 CRC32 253345a6 后退出。遇到任何错误停止，不启动。
4. 重新打开 MobaXterm。确认仍在同一次上电的 ECNT>。只对刚传好的裸 FIT 执行 bootm 0x81800000。不要使用原版完整槽的偏移地址。核对版本 2026.07-xrwan-diag1，预期停在 U-Boot>。串口逐条输入，发现丢字立即停止。
5. Mac 由操作端临时配置 192.168.255.2/24。AP 默认 recovery_port=wan，每轮运行 http_recovery，记录 XR start 和 XR end 各两行。主循环正常时 90 秒退出，也可 Ctrl+C。只读 http://192.168.255.1/，正文应为 XR1710G RAM NET LAB GET ONLY。不要用上传验证。
6. 首轮保留默认值，核实 WAN0=24。第二轮在提示符执行 setenv xr_wan0 2，再运行 http_recovery，核实 WAN0=2。第三轮执行 setenv xr_wan0 后重复首轮。每轮保持同一链路，清除 Mac 的目标 ARP 缓存，发送同样次数 GET，核对 ARP、设备 MAC、正文和计数变化。若读回不符合预期，或串口、网卡异常，不作因果判断。
7. 不执行 saveenv、升级、擦写或分区命令。结束诊断后正常重新上电，不按 Reset，不打断原启动。清除 Mac 临时地址并复核三频和管理面。90 秒是 HTTP 循环超时，不能防硬件卡死，也不会自动恢复网络。UBI 挂载和引导器其他命令并无全局写保护。

## 依据与限制

实机原版在 WAN 接线下未收到 ARP 回复。原版退出会先关转发再清零统计，rtl8261_diag 的 PHY5 属于 LAN。Linux 的板级设备树将 WAN 接到 GDM2/PHY8，万兆 LAN 接到 GDM4/PHY5。旧 U-Boot 选择 wan 可强制 TX 走 2，但运行时 WAN0 仍使用 GDM4 的源端口 24。Linux 在退出 GDM2 回环时使用 2。此差异是否影响当前硬件尚待验证。未强制开启回环通道、修改 PHY 电源或改写 MDIO。

诊断输出只读 GDM2 MIB 低 32 位、转发配置、QDMA0 DMA 索引和软件最近一帧状态。计数可能累计或回绕，须结合抓包。试验使用已有 GDM4 补丁，两组共用相同镜像。拒绝 HTTP POST，禁用 HTTP 刷写分支和 DHCP，未链接 xrboot。GO 工具只内嵌一份诊断 FIT，不携带系统和配置。未验证真实 Windows 串口、硬件启动或 WAN 收发。

## 复现

使用 README 固定归档与原槽，在全新 ARM64 Linux 目录执行。Windows 构建在单独的临时 windows 源码副本中进行，不放私有 assets。

~~~sh
make -f "$SRC/Makefile" UB_TAR="$UB_TAR" SLOT="$SLOT" LOCALVERSION=-xrwan-diag1 xrwan-ram.fit.lab
cp xrwan-ram.fit.lab "$WIN/"
cd "$WIN"
XR_NETLAB_TEST="$PWD/xrwan-ram.fit.lab" go test -run TestNetLab -count=1
CGO_ENABLED=0 GOOS=windows GOARCH=amd64 go build -trimpath -buildvcs=false -tags netlab -o XR1710G-WAN-RAM.exe .
~~~

两次独立构建 FIT 一致，控制 DT、shim 和二级二进制均已回读比对。GCC 12.2、Go 1.27.5。不同工具链输出可能变化，摘要不符时停止并重新审阅，不放宽工具限制。

- FIT SHA-256 c43e1227623faf3f047f8164088be4fb0e2bed9f98d7e5fa3fdeed69737c62f3
- EXE SHA-256 fa7b63386d260dc523be49ce8168b84490f7df95ff3976c409bc2a75213fce7b
