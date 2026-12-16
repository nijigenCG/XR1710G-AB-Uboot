# XR1710G T3 离线签名与迁移测试

**禁止刷写。** 试验对象是此前两份已固定 SHA-256 的实验 FIT。未在镜像中安装升级器、公钥或健康确认进程。此包不能交给原 sysupgrade、U-Boot 网页或 RC3。未迁移在线设备。

## 判槽和写入

- 本机只读检查显示根为 fit0，/rom 源名为 /dev/root，设备号与 /sys/block/fit0/dev 相同。fit0/slaves 为空。内核 fitblk 的 /sys/devices/platform/fitblk/lower_dev 指向 ubiblock0_0，父卷为 fit。/overlay 为 ubi0_4，名称为 rootfs_data。现有单槽必须被拒绝，分配前还须解决 0 个可用 LEB 的布局问题。
- T3 在原事务进入写入、提交环境和每次健康采样时重新检查运行槽。要求启动参数唯一、试用代号相符，实际 lower_dev、卷名、只读 SquashFS 设备号、UBIFS 卷号、可写标志、Overlay 上层及工作目录一致。拒绝 tmpfs、额外挂载覆盖和矛盾的参数。判槽使用实机样式的测试数据，尚未在双槽硬件运行。
- 固件签名按槽独立验证。消息由换行分隔的 gemtek,xr1710g、ab1、xr-ab-t1、config-v1、小写槽名、十进制字节数构成，最后一行也以 LF 结束，再追加原始 32 字节 SHA-256。Ed25519 签名为 64 字节。Linux 传输层只从 /rom/etc/xr-ab.pub 读取独立的 32 字节原始公钥，缺失即拒绝。实验 PEM 只用于离线复验，不能作为生产信任根。
- 验签后查验完整摘要，按固定项目布局核对 FIT 默认配置、标签、三段顺序、对齐、边界、各段摘要、DT 板型、槽位、rootdisk 引用和启动参数。没有实现版本防降级、可信启动链或在线密钥轮换。上层仍需安全解包、实施发布策略和生成单次试用票据。

## 配置

ab_config 接受由受信调用方打开的源 /etc 和新候选卷空 upper 目录描述符。生产检查要求目标是不同于现用 Overlay 的 UBIFS。调用方仍须先核实目标卷名、挂载身份与空目录，失败则丢弃未完成的候选树。没有在线挂载或格式化入口。

在受限目录中用 RC3 备份的 42 项做迁移试验，选入 14 个 UCI 文件、3 个 SSH 主机密钥、2 个 RADIUS 文件、shadow 和 hosts。网络、无线按字节复制，不调整功率。每项排除符号链接、硬链接及覆盖，权限固定 0600，写入同步后复读比对。没有复制启动脚本、定时任务、引导配置或 fstab。此清单针对本机，不是完整备份。实际访问权限、账号与服务兼容性仍需上机确认。配置测试仅跳过真实 UBIFS 设备要求，未使用真实闪存。

## 复现与验收

在 T2 描述的 ARM64 构建目录设置 STAGING_DIR、TARGET、TARGET_CC、LAB、SRC。DTC_LIB 指向构建树的 u-boot-v2026.10/scripts/dtc/libfdt。仅在私有空目录生成一次性实验密钥，结束后销毁。

~~~sh
umask 077
/usr/bin/openssl genpkey -algorithm Ed25519 -out test.key
make -f "$SRC/Makefile" TARGET="$TARGET" TARGET_CC="$TARGET_CC" LAB="$LAB" DTC_LIB="$DTC_LIB" LAB_KEY="$PWD/test.key" pair-lab ubi-test boot-test serial-test
~~~

主机与目标 musl 程序均通过验签、错槽、截断、篡改、越界、重算内部摘要后伪造 DT 槽位、挂载冲突与试用票据测试。主机事务及配置测试另通过 ASan 和 UBSan。原有 108 项启动模拟与串口回归通过。配置测试在独立私有目录准备 fixture/etc 后执行 config-test。

本轮 NAS 留档 ab-t3.tar.lab 为 43284480 字节，SHA-256 为 d060fbed2cb35b2f23bca2f0d6ed9b32c75eb3d8fa3a79e79fb7b0e2500f5af7。仅包含 fit_a、fit_b 和各自的 .sig。重新解包后，目标 musl 程序使用归档外的测试公钥复验两份签名。重新生成密钥会改变签名及包摘要。
