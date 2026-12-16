# XR1710G A/B T2 存储后端

实验分支仅供离线开发。未改变 T1 二级引导、默认启动命令、Windows 恢复工具或运行中的 AP。没有可刷写包、部署目标或命令行写入入口。

## 边界

- Linux 在单进程内通过 ab_begin 取得互斥锁，绑定调用方核实的挂载信息。一次会话只允许一次升级、清理或一次完整试用判定。返回错误也必须结束会话，重新读取持久状态。建议独占维护窗口，文件锁不约束不遵守协议的旧工具。
- ab_env.c 接受两份 16384 字节的小端 CRC32 冗余环境。要求序号模 256 相邻、布局为 ab1、启动命令为 xrboot，拒绝重复键、不完整试用字段和未知 xr_ 字段。仅更新双槽状态，其他键值沿用当前副本。不会把空白或坏 CRC 的原机环境自动转成双槽。
- ab_store.c 复查源内容、非活动槽和环境快照，回读完整镜像核对 SHA-256。环境写入前再次逐字节比对两份快照，只写另一份并回读比对。健康确认和回滚清理沿用 T1 双份同步规则。源缓冲区必须在整个会话保持只读且有效。
- ab_ubi.c 通过 libubi 获取 ubi0 及 MTD 信息。板名、分区名称、起点、容量、最小 I/O 和 LEB 大小必须匹配。仅接受 ubootenv 与 ubootenv2 各 9 块动态卷，以及 fit_a 和 fit_b 各 529 块静态卷。实机只读核实两环境卷各 1142784 字节，记录仅占前 16384 字节，读写前要求尾部全为 FF。双槽 FIT 尚未创建。核对设备号、卷名、损坏位和更新标志。使用 UBI_IOCVOLUP 申请独占更新，失败直接返回。没有 MTD 写入、卷创建、擦除或调整大小路径。中断留下更新标志时拒绝自动续写。
- 调用方仍须实现可信签名清单和板型、槽标签、DT 验证，核实实际根挂载及 Overlay、试用票据、配置迁移及外部健康证据。authorize 与 overlay_ok 为必需回调，测试替身不能用于部署。后端不解决硬件卡死复位和双副本冲突恢复。

## 验证

在飞牛 ARM64 新建空构建目录。SRC 指向仓库 src，LAB 为原始 A/B 实验 FIT 所在目录，STAGING_DIR 为 ImmortalWrt 工具链目录。主机需要 OpenSSL 和 zlib 开发包，目标需要静态 libubi-utils、libcrypto 和 libz。

~~~sh
export STAGING_DIR
make -f "$SRC/Makefile" LAB="$LAB" TARGET="$STAGING_DIR/target-aarch64_cortex-a53_musl" \
  TARGET_CC="$STAGING_DIR/toolchain-aarch64_cortex-a53_gcc-14.4.0_musl/bin/aarch64-openwrt-linux-musl-gcc" \
  ubi-test boot-test serial-test
~~~

主机回归和 ASan/UBSan 事务、存储测试均通过。两份已固定摘要的 FIT 各 21639168 字节。模拟卷覆盖双向升级、序号回绕、坏 CRC、截断、空间不足、授权失败、候选回读不符、写入时环境改变、失败后禁止重试、双份清理及转正。另通过 108 个启动场景、8 项卷与标签检查及串口回归。

目标 musl 静态程序在飞牛执行。check-musl 使用模拟传输，check-ubi 链接真实 libubi，检查卷参数和关闭状态，未获取写锁或打开 UBI 设备。没有验证真实 ioctl、NAND 掉电原子性、环境与板载引导互操作或看门狗复位。下一步先做只读布局与挂载核查，切勿将现有单槽系统套入此后端。
