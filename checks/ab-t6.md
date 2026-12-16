# XR1710G UBI 2.0 首次迁移前检查

**停在刷写之前。没有执行重启、保存环境、卷操作或分区写入。** 本轮仅适用于现场核对过的 Gemtek XR1710G 和这次 7c3da86a 备份。不得将实验文件交给 sysupgrade、U-Boot 恢复页或原版 RC3 的刷写入口。换设备、换配置、更新固件或校验不一致时必须重新准备。

## 离线交付

| 文件 | 用途和边界 |
|---|---|
| uboot-ram.fit.lab | 已核验的 T5 临时引导，无分区前缀，仅 RAM |
| secondary.partition.lab | 二级引导整区候选，1 MiB，保留本机 0x2100 字节前缀、原厂读取范围和新 FIT 之后的尾部。默认仍走原 fit，不自行启用双槽。禁止拿它当 RAM FIT |
| m1.fit.lab | 独立 RAM 维护镜像，包含配置、主机密钥和口令材料，严格私有。无网络服务，不自动迁移，不能替代日常救援 R1 |
| SHA256SUMS、payload.sha256、tests.txt | 外层校验、M1 内部文件校验和离线测试摘要。校验值不能替代可信分发 |

M1 使用 T5 的内核与 R1 派生设备树。只在临时 DT 中启用 NAND，除原 UBI 区外将分区标为只读。原 UBI 区临时标为 xr-maint 并移除 linux,ubi，避开当前内核按设备树及名称自动附加的路径。板上若已出现 UBI 设备、生产挂载或几何不符，立即停止。PID 1 只挂载 proc/sys、验证内存文件并为串口提供基础工具，没有自动附加、格式化、分区写入或改名动作。维护环境含手动修改卷的工具，因此不能把它当作硬件写保护。R1 仍默认关闭 NAND。

## 已核实的单槽状态

- 实机 UBI 起点 0x700000，大小 0x1b700000，最小 I/O 2048，LEB 126976 字节。可用 0，坏块 0，坏块保留 80。六个卷均无损坏或未完成更新标记。原 fit 动态卷 170 LEB，与归档发布包补 FF 后完全一致。两份 9 LEB 环境卷全 FF，没有有效的持久环境。
- 原厂引导、uenv、DSD、二级整区、fit、两环境、factory、provisioning 共九项完整摘要与备份一致。原始二级有效文件长度 908722，整区后缀并非全 FF，不能用补 FF 的短文件冒充整区备份。新 FIT 比旧 FIT 长 5776 字节，需保留原整区备份。原厂 bootcmd 从偏移 0x2100 加载，控制 DT 和 shim 已与原件逐字节对比。
- 实机 21 个配置文件组合摘要与私有快照一致。5 GHz、6 GHz 功率均为 30 dBm，未改动。双槽采用 21 项白名单，未承诺迁移其它软件、启动项或自定义脚本。单槽临时副本使用原 upper 归档。归档不等于完整 UBIFS 或全部扩展属性。
- fstools 907cf449 的 mount_overlay 在状态未知或 pending 时执行 overlay_delete。仅写 upper 会有首启丢配置风险。三份 UBIFS 都预置 .fs_state 指向 2、work 和原机 34 个字符设备 0:0 删除标记，避免重放本版已完成的 uci-defaults。仅限匹配的同版根文件系统。

## 分配与回退边界

保持 fit、ubootenv、ubootenv2、factory、provisioning 原 ID 和内容。不能直接缩小挂载中的 UBIFS。候选方案从外部 RAM 完成原配置离线回读后，重新建立 256 LEB 的兼容 rootfs_data，优先回读验证原系统配置。r_stage 265 LEB，fit_a 和 fit_b 各 529 LEB，均为静态卷。data_a 和 data_b 各 793 LEB，为动态卷。总占用 3165 LEB，比原 rootfs_data 少 64 LEB，余量 7.75 MiB，不借用坏块保留。现场空间缩水或配置增长需重算。

模拟 21 个布局边界。移除旧配置卷后、重建空卷后、写入中断时三种状态都需要外部 RAM。不得让无配置的旧系统直接接入生产网络。原 fit 和 r_stage 的名称切换必须在一次 UBI_IOCRNVOL 中同时保留 legacy_fit 与 fit。只验证了抽象状态及逆向改名，未模拟 NAND 电气掉电、坏块、UBI 后台操作或整区引导中断。

## 现场放行顺序

1. 重新核对设备、供电、备份和配置快照，Windows 离线保存 RC3、原机完整备份与校验文件。关闭 MobaXterm 后重新插拔 CH340 并核对实际 COM 号。RC3 文件校验通过，未实测整机重建。RC3 的 REBUILD 会清空 UBI，不是无损撤销。
2. 在取得现场启动指令后，先验证 ECNT 可交互、RAM 二级可启动并能返回原系统。再验证 M1 串口、载荷摘要、设备树和生产卷未自动附加。M1 只能经隔离链路传输。QEMU virt 只验证通用内核和 CPIO 文件，不验证实板引导和 NAND。
3. 进入首次写入前再次停下。原启动路径、整区回读、可用外部恢复链路及掉电处置都通过后，才能考虑持久写入。原厂 bootloader、uenv、DSD 不参与修改。两环境空白时禁止从 Linux 默认值合成环境。保留原 fit 可启动直至新槽和 R1 独立验收。
4. 已发布的 T5 试用程序禁止转正，且当前默认 bootcmd 未调用 xrboot。切换策略前必须在板上验证真实环境保存和冗余重选。此包不具备无人值守晋升、早期卡死硬复位或全自动无损恢复能力。

## 复核办法

在空的 NAS Linux 私有临时目录准备通过独立摘要验证的 old 备份、lab 下的 T5 文件、原版 root 和仅含 21 项的 fixture/etc。使用 OpenWrt 主机工具、fakeroot、mkfs.ubifs、GNU tar 和 QEMU。把 TMPDIR 指向该目录，权限掩码设为 077。使用 src/Makefile 的 prepare-data、maintenance、boot-test、serial-test 目标，S 和 L 指向对应 OpenWrt 构建树和 Linux 6.18.60。禁止在源码树中构建或提交私有材料。每次独立生成 UBIFS UUID，M1 整包哈希随之变化。test_migration.py 仅检查此构建生成的非压缩 UBIFS 数据节点，不替代内核挂载或 fsck。
