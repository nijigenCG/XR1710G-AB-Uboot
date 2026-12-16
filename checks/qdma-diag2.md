# XR1710G 万兆 LAN 诊断 2

仅供现场 RAM 测试。没有完成硬件验证。上一版说明仅适用于 d6f28f4，不能混用镜像、工具和校验值。

## 现场流程

> 本机现场记录（2026-12-16）：从 MobaXterm 切换到工具时，仅关闭会话后曾读不到原厂 ver。停在空白 ECNT> 并关闭会话后，保持 AP 供电和板端接线不动，只拔插一次笔记本端的 CH340G USB 接头。等 Windows 重新识别，核对当前 COM 号，再运行工具。传输或写入期间不要拔插。原因尚未确认。

1. 把 ZIP 解压到 Windows 本地，先确认串口正常，关闭其他占用 COM 口的程序。仅在可以中断网络时继续。隔离其他网线，Mac 直连万兆 LAN，提前插好，让本次冷启动先测 LAN。不要接 CH340 的 VCC，不要按 Reset。
2. 正常上电打断第一级，在空白 ECNT> 关闭串口会话，按上方记录重新插拔 USB 并核对 COM 号。运行 XR1710G-QDMA-RAM.exe，输入实际 COM 号及 RAM。仅在显示 889186 字节、CRC32 b54c066a、校验通过时继续。工具不自动启动。任何失败停下，不要继续输入启动命令。
3. 退出程序并重新打开 115200 8N1 无流控串口，在同一次上电的 ECNT> 执行 bootm 0x81800000。仅适用于本次裸 FIT。核对 2026.07-xrqdma-diag2 及 U-Boot>。不执行 saveenv，不使用网页上传，不写分区。
4. 确认 Mac 临时地址 192.168.255.2/24 已就绪，串口执行 printenv recovery_port 确认 10g，然后执行 http_recovery。启动后立即通知 Mac 操作端复测 192.168.255.1，保留 XR start、XR end 和全部 WARNING。正文应为 XR1710G RAM NET LAB GET ONLY。正常循环 90 秒后退出，无法防硬件死机。
5. 保持物理端口不动，先比较同一模式重复启动，再做 auto。若出现超时或串口异常，先检查日志，不连续重试。取证结束后恢复原 WAN 布线、正常重启且不打断启动，清理 Mac 临时地址并核实三频。无全局 NAND 写保护，不能无人值守。

## 诊断依据

diag1 的强制 LAN 模式出现 GDM4 来源 0x18 和 c0000800，随后自动模式在 HTTP 监听前发送 0/2，返回 -110。自动广播先后使用 fport 1 和 4，可能共用队列 0 的待完成描述符。退出时 cfg=14080078 的 RX busy 位为 1，TX busy 位为 0，不能据此判定两个发送端口损坏。GDM2 数据不能替代 GDM4 的测量。

本版以 ab7fd65100f1 和诊断 1 为基线，从 naoki66/XR1710G-http-uboot 的 61a18a4231 版 drivers/net/airoha_eth.c 选取接收逻辑。只在首次寻找已完成的偶数描述符，之后按序消费，重置队列时清掉对齐和分片状态。排空分片并丢弃无效长度。按上游策略仅统计溢出位，不以该位单独拒收。当前补丁没有重写 SerDes 或强制复位 QDMA，WAN 收发仍待验证。

q0 submitted 记录新提交次数。timeout 的 new 记录新提交后超时，prior 记录复查之前的描述符超时。seen 为已处理描述符，arp 为未带 VLAN 标签的 ARP 类型帧，均不代表应用成功。对比起止 GDM4 和 q0 统计。没有安装 xrboot，HTTP 拒绝 POST，无 DHCP，禁自动同步 factory。保留上游 8 项未使用函数警告。

## 复现

沿用 README 的固定归档和环境，空 ARM64 工作目录执行以下命令。WIN 是临时 windows 源码副本，勿放私有资产。

~~~sh
make -f "$SRC/Makefile" UB_TAR="$UB_TAR" SLOT="$SLOT" LOCALVERSION=-xrqdma-diag2 xrqdma-ram.fit.lab test-qdma
cp xrqdma-ram.fit.lab "$WIN/"
cd "$WIN"
XR_NETLAB_TEST="$PWD/xrqdma-ram.fit.lab" go test -count=1 -run 'TestNetLab|TestCRCAndControls'
CGO_ENABLED=0 GOOS=windows GOARCH=amd64 go build -trimpath -buildvcs=false -tags netlab -o XR1710G-QDMA-RAM.exe .
~~~

已验证两次 FIT 构建一致、三段载荷回读、接收路径主机模拟、Windows 交叉编译及串口模拟。主机测试不模拟硬件缓存一致性、真实 DMA 或链路训练。

- FIT SHA256 a8617a7afe5d75a464b92f3426c50a374444a0d89af33696a39dcb3a4cf0c13a
- EXE SHA256 371e11df279e93724319e6d6a92467e5a57982e73c914a9bd12347b48006d310
