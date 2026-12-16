# XR1710G 万兆 LAN 大文件传输诊断 3

本版只能在现场通过串口装入 RAM。使用与当前固件等长的合成数据，按块逐字节比较并计算 CRC32。它不保存完整文件，不检验正式恢复网页的缓存分配、镜像识别、擦写、断电恢复或 A/B 回滚。不可作为刷机固件或上传到任何恢复页面。未完成实机验证。

## 使用

1. 把工具包解压到笔记本本地。现场允许断网后，将 Mac 网线直连万兆 LAN，拔掉其他网络连接，提前插好。Windows 保持串口 115200 8N1，无流控，只接 GND、RX、TX，勿接 VCC。
2. 正常重启打断原厂第一级，停在空白 ECNT>。关闭 MobaXterm 会话，仅拔插一次 Windows 端 CH340G 的 USB 接头。留住 AP 供电及板端接线，复核新 COM 号。运行 XR1710G-TRANSFER-RAM.exe，输入实际 COM 号和 RAM。传输时不拔插。只有工具明确报告 RAM 校验通过并与本文件末尾校验值一致时才能继续。
3. 退出工具，重新打开串口。同一次上电的 ECNT> 下，刚传好的裸 FIT 使用 bootm 0x81800000。确认 2026.07-xrtransfer-diag3。若有任何版本或校验不符，停止。不要保存环境，不执行升级命令。
4. 在 U-Boot> 核对 printenv recovery_port 为 10g。等待 Mac 端配置好 192.168.255.2/24 后，执行 http_recovery，发回 XR start。服务主循环正常时 180 秒退出，保留 XR3、XR end 和 WARNING。不要在测试传输过程中退出。结束后恢复原 WAN 布线，按正常流程重启，不按 Reset、不打断启动。Mac 清理临时地址并复核三频。
5. 如无法连接，保留日志，避免盲目重试。此镜像继续关闭 DHCP、自动同步 factory 和 HTTP 刷写分支。主循环超时无法应对硬件死机，其他 U-Boot 命令及 UBI 仍不具备全局写保护。

## 测量协议

操作端确认路由及目标设备 MAC，禁用代理、重定向和自动重试。必须先确认 GET / 精确返回 XR1710G TRANSFER LAB 3 和换行。只向 /xr3-test 发送原始二进制 POST，Content-Length 固定为 21582131，禁用 Expect 和分块传输。第 i 字节为 i 对 256 取余，从 0 开始。仅 HTTP 200 不足以通过，需同时收到 XR3 PASS 21582131 3c187727 正文以及同一轮串口 XR3 PASS bytes=21582131 crc=3c187727。一次只允许一个请求，任何异常应核对串口并停止。记录耗时、总字节和收发队列快照。按数据字节计算应用层吞吐量，不代表万兆物理极限。

## 离线复现

使用与诊断 2 相同的固定归档和原始槽。新建空 ARM64 临时目录，WIN 指向只含 Windows 源码的临时副本。主机测试需要 zlib 开发头文件。

~~~sh
make -f "$SRC/Makefile" UB_TAR="$UB_TAR" SLOT="$SLOT" LOCALVERSION=-xrtransfer-diag3 xrtransfer-ram.fit.lab test-transfer
cp xrtransfer-ram.fit.lab "$WIN/"
cd "$WIN"
XR_NETLAB_TEST="$PWD/xrtransfer-ram.fit.lab" go test -count=1 -run 'TestNetLab|TestCRCAndControls'
CGO_ENABLED=0 GOOS=windows GOARCH=amd64 go build -trimpath -buildvcs=false -tags netlab -o XR1710G-TRANSFER-RAM.exe .
~~~

## 第三版校验值

- RAM 裸 FIT 889794 字节，CRC32 1565f1d1
- FIT SHA256 db11605af51f4bcd017a249c7f69b42e6338b8e69f7175dfd362a319bc752a3e
- Windows EXE SHA256 73731262d9a3c21f5391641dc7566e26617d38de386692d7fbb4ba938eaf444e
