# XR1710G T5 试启动集成包 · 禁止刷写

这是离线实验归档。禁止提交给 sysupgrade、U-Boot 恢复页或 Windows 线刷工具。不能直接用于现有单槽设备。没有 NAND 分区迁移命令，不修改原厂一级引导，不提供持久二级引导镜像。不要把已有的单槽 fit 卷当成救援卷。

## 包内容与行为

- uboot-ram.fit.lab 是不含槽前缀的二级 RAM 引导。含万兆 LAN、QDMA、HTTP 头修正和 xrboot 命令。保留原 bootcmd，尚未自动调用 xrboot。手动调用 xrboot 可能保存环境，不能在生产机演练。
- fit 是 R1 内存救援。用设备树关闭 SPI NAND、PCIe、NPU 等。检测到 MTD 或 UBI 时不开放网络。仅在隔离 LAN3 成功配置后以固件自带 uhttpd 提供 192.168.255.1 静态状态页。没有 DHCP、上传、刷写、自动重建或配置还原功能。串口 shell 仅供现场诊断。
- fit_a 和 fit_b 是分槽 FIT，分别选择 data_a、data_b。复用 7c3da86a 的 SquashFS 文件和设备树。内核用飞牛独立源码副本编译，基线与发布二进制不完全一致，模块 ABI、真实挂载和无线仍需实板核验。只增加试运行程序、procd 入口与启动链接、两个实验公钥。沿用实验包的六个旧升级及恢复入口隔离措施。
- 原生 procd 只能判断进程状态，不能校验两份 UBI 环境和试启动票据。因此仅出现 xr_trial 时启动一次 xr-trial，不启用 respawn。程序通过设备树、挂载和两份环境识别已消费的试用，使用 T4 检查，禁止 UBI 写入和晋升。开机满 180 秒，再次确认已消费记录才请求正常重启。即使完全健康也会回退。出现冲突或无法验证时不发重启请求。返回稳定槽依赖下次实际执行 xrboot。
- 预留 /tmp/xr-trial/challenge 与 reply 供独立验证端原子交换。实验密钥为一次性生成，包内只有公钥。没有可用的外部签名服务或无线探针，不能自动确认。试用程序卡死、用户态启动失败但 procd 继续喂狗、内核看门狗 probe 之前卡死仍可能需要现场介入。
- fit_a.sig、fit_b.sig 沿用 T3 签名域 xr-ab-t1，属于同一格式版本。SHA256SUMS.sig 覆盖清单。test.pem 仅用于验证实验包内部一致性，不能作为独立信任来源，不提供硬件安全启动。

## 构建与复核

基线 FIT SHA256 为 f1dd7b6290a49e143084eb2a30d6174c80a688198c1c75660017b2d529769aa0。对独立 Linux 6.18.60 构建树应用 src/airoha-trial.patch，按 src/airoha-trial.config 配置并验证最终配置仅开启 WATCHDOG_SYSFS。沿用 OpenWrt GCC 14.4.0 和 ARM64 Kbuild，构建 Image。此次 Image SHA256 为 657623283a309a8c2bd01348e5fb84ffe0038575aa79d89332fa3718b3f984dd。

按 README 的固定上游归档和本机核验过的 SLOT，用 LOCALVERSION=-xr-ab-t5 构建 xr10g-ram.fit.lab，运行 test-10g、test-qdma、parser-test、env-test。在全新目录准备独立的实验 Ed25519 密钥，xr-ab.pub 为签名公钥的 32 字节原始值，xr-health.pub 为另一把公钥的 PEM。仅传入实验签名私钥路径，不得使用生产密钥。

~~~sh
make -f "$SRC/Makefile" T5=1 S="$S" L="$L" F="$F" TARGET="$TARGET" TARGET_CC="$TARGET_CC" DTC_LIB="$DTC_LIB" RAM_FIT="$RAM_FIT" LAB_KEY="$LAB_KEY" t5-bundle
~~~

检查包括 FIT 各段和哈希、文件系统差异、模拟双向事务、实际 A/B 签名、归档回读。QEMU virt 只验证内核、CPIO、PID 1 与回环接口。虚拟平台无法打开初始板级控制台，未验证真实 UART、LAN3 页面、硬件看门狗、NAND、无线、断电和重启回滚。仍需评审迁移、引导切换及现场救援路径。
