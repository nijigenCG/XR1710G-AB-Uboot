# XR1710G HTTP 末行解析诊断 4

## 现场证据

第三版万兆 LAN 使用 curl 8.7.1 发出 151 字节请求头时，原解析器报告 missing Content-Length，尚未进入接收回调。Mac 显示的 134169 字节是客户端送出计数，不能当作设备接收量。将长度移至前面且分开发送头与正文后，设备与客户端均确认 21582131 字节、CRC32 3c187727，耗时 4.51 秒，约 38.27 Mbit/s，含 50 毫秒人为等待。QDMA 发送完成 7425/7425，新旧等待超时均为 0，GDM4 drop 保持 13，接收溢出标记 34，拒收 0。启动阶段仍出现 qdma0 stop timed out。

在 Mac 回环重放相同 curl 命令得到完全相同的 151 字节测试用例。使用固定归档中实际 http_post_request 和 lwIP 查找函数，仅改变是否应用补丁，成功隔离请求头顺序因素。crlfcrlf 指向头尾分隔符的首个回车，原搜索范围不包含末行 CRLF。补丁将范围延长两个字节，保留原长度上限，不包含正文。首行、中间、末行、大小写与制表符、缺失和不完整请求头已做主机回归。未确认更早的真实刷机中断是否同因。

## 现场验证

只在允许停网且人员在场时操作。提前解压到 Windows 本地。沿用第三版的合成数据校验协议，未启用 DHCP 或 HTTP 刷写。不要上传真实固件或写入分区。不能据此证明 NAND 写入、完整镜像缓存或 A/B 回滚可靠。

1. Mac 直连万兆 LAN，隔离其余网线。串口 115200 8N1 无流控，保持 GND/RX/TX，不接 VCC。正常重启并打断第一级，停在空白 ECNT>。关闭 MobaXterm，仅重插一次笔记本端 CH340G USB，保持 AP 供电，复核 COM 号。
2. 运行 XR1710G-HTTP-RAM.exe，输入实际 COM 号与 RAM。传输中不拔插。工具报告通过且与末尾长度和 CRC32 一致后退出。出错立即停止。
3. 重新打开串口。同一次上电且仍为 ECNT> 时，刚传好的裸 FIT 用 bootm 0x81800000。确认 2026.07-xrhttp-diag4 和 printenv recovery_port 为 10g，等待 Mac 临时地址就绪。禁止 saveenv。
4. 执行 http_recovery，立即发送 XR start。主循环正常时 180 秒自动退出。Mac 须先确认设备 MAC 及 GET / 正文为 XR1710G HTTP LAB 4 加换行。只向 /xr3-test 发合成数据，禁止代理、重定向及自动重试。先复测原 curl 的 Content-Length 末行请求，正文第 i 字节为 i 对 256 取余。保留 XR3 和 XR end。仍以 XR3 PASS bytes=21582131 crc=3c187727 和 HTTP 200 正文 XR3 PASS 21582131 3c187727 双重核对，XR3 是共用测试协议标识。发生错误先停止核对。退出后恢复原布线、正常重启及清理 Mac 临时地址。
5. 此版不改动生产固件。现场未验证，串口工具不会自动启动。其他 U-Boot 命令及 UBI 挂载没有全局写保护。

## 构建

沿用 README 中固定归档和原机槽，使用空的 ARM64 临时目录及只含 Windows 源码的 WIN 临时副本。主机测试需要 zlib 开发头文件。

~~~sh
make -f "$SRC/Makefile" UB_TAR="$UB_TAR" SLOT="$SLOT" LOCALVERSION=-xrhttp-diag4 xrhttp-ram.fit.lab test-http
cp xrhttp-ram.fit.lab "$WIN/"
cd "$WIN"
XR_NETLAB_TEST="$PWD/xrhttp-ram.fit.lab" go test -count=1 -run 'TestNetLab|TestCRCAndControls'
CGO_ENABLED=0 GOOS=windows GOARCH=amd64 go build -trimpath -buildvcs=false -tags netlab -o XR1710G-HTTP-RAM.exe .
~~~

## 第四版校验值

- RAM 裸 FIT 889778 字节，CRC32 d510d7ce
- FIT SHA256 9e7b6fbff031727a28510c825cd499a0ce3c6358fe9e837bf4216590e2d66d92
- Windows EXE SHA256 8f228d7e1c61bb4fb66a98d60b7c16498d656f1ecec2023d66588ffbb8efe933
