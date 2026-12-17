# XR1710G 双槽 U-Boot · 离线开发版

**禁止刷写。** 这是针对 Gemtek XR1710G UBI 2.0 的实验源码，已用独立 RAM 诊断版验证万兆 LAN 传输，双槽启动尚未在板上验证。A/B 构建无迁移或部署目标。另有面向现有单槽固件的 [Windows 单文件救援助手 1.0 RC2](windows/README.md)，会在明确选择后发送命令，含二级 U-Boot RAM 救援、回读校验、配置回填与可选重启。仅在设备旁有人、有可用回退路径并完成评审后开始硬件验证。设计目标见 [DESIGN.md](DESIGN.md)，以本文为当前实现边界。

## 当前里程碑

- [x] [生产级双槽免串口升级、LuCI 界面与 R1 Web 救援实机验收](checks/ab-prod.md)。已完成 `xr-ab` CLI、60 秒本机自主健康转正、LuCI `luci.xr_ab` 一键升级界面及 `fit-r1-web` 独立 Web 救援镜像，并在 XR1710G 实机完成 `A → B`、`B → A`（经 `luci.xr_ab` RPC）、`switch --mode trial → rollback → clear` 与 `ubi0_5` R1 救援卷全量回读校验。

- [x] [M2 万兆有线维护及签名转正候选](checks/managed.md)。仅离线验证，现场引导、迁移和回滚未执行。

- [x] [T6 刷写前准备](checks/ab-t6.md)。M1 与二级过渡候选仅做离线核验，未刷写，板上验收仍待进行。

- [x] [T5 试启动集成包与 R1 内存救援](checks/ab-t5.md)。仅离线验证，禁止刷写，尚未实现无人值守验收。

- [x] [T4 本机健康门槛、签名回执和试启动看门狗离线验证](checks/ab-t4.md)。尚未接入完整固件或现场验收。

- [x] [T3 实验签名、挂载核验及配置迁移测试](checks/ab-t3.md)。只生成一次性密钥签名的实验包，未部署。

- [x] [T2 环境编解码、Linux UBI 后端和离线测试](checks/ab-t2.md)。未在设备上执行读写，未接入升级入口。

- [x] [A/B T1 离线事务及故障注入](checks/ab-t1.md)。T1 使用文件测试后端。

- [x] [万兆 LAN 现场结果和候选包边界](checks/lan-recovery.md)。诊断版 8 次合成传输通过，主干候选包仅离线验证。

- [x] 按上游固定提交构建二级 U-Boot。原厂引导不动。为减少维护量，保留上游树，只提交板级增量和构建配方。
- [x] 编入 xrboot 命令，默认 bootcmd 未改。去掉 board_late_init 中自动同步 factory 的调用，避免该路径在读失败或不一致时重建校准卷。这不等于 UBI 挂载绝对只读。上游手动 HTTP 恢复仍可能破坏布局。
- [x] 生成分槽 FIT 和独立诊断 FIT。离线检查 A/B 的设备树、内核参数、根卷、镜像标签和哈希。两个系统使用相同的已发布内核及实验根文件系统。只封锁六处旧入口，未审计所有直接写盘路径。
- [x] 编译实际 C 决策函数做模拟测试。Python 串口工具只接收，QEMU virt 已执行救援 /init。
- [ ] 现场只读核实板修、电平、启动日志、双份备份及恢复链。核实 UBI 可用容量、卷 ID、环境 CRC 与原厂回退。
- [ ] 现场先验证现有引导能在 RAM 加载诊断 FIT，核实内存布局、串口、隔离 LAN3 和实际 NAND 状态。再决定是否需要定制二级引导。
- [ ] 按现场数据完善持久化、升级写入、外部健康确认、超时复位和人工恢复。通过断电、双份环境损坏、卡死与网络故障测试前禁止无人值守。

## 状态协议与风险

xrboot 是**可写环境**的实验命令，不是查询命令。只有在 UBI 已挂载、环境有效且 xr_layout=ab1、xr_confirmed=a 或 b 时选择生产槽。否则仅尝试带 R 标签的 fit。无法挂载则返回失败。命令返回后不会自动启动 HTTP 恢复。旧默认 bootcmd 不会执行 xrboot。

试用要求 xr_pending 为另一槽、xr_tries=1、xr_ticket 为 32 位小写十六进制标识、xr_sha256 为 64 位小写十六进制候选 FIT 摘要。先在内存改成 0，再交替保存、重读两份环境，核对每次实际选中副本和状态。任何一步失败均不进入试用槽。核对静态卷实际有效字节的完整 SHA-256 后才把带 xr_trial 的内核参数交给候选。候选加载返回则尝试确认槽，再尝试 R。下次再次执行 xrboot 时，已消费状态只选确认槽。引导程序不自行晋升。Linux 事务核心在模拟后端测试晋升。两次 env_save 会持久化整个当前环境，不能在存在临时变量或未验证环境格式的设备上试用。测试只模拟了存储接口，没有证明真实 NAND 写入原子性、序号翻转或断电行为。

载入前检查卷大小、更新标记、损坏状态，载入后检查 FIT 格式和配置标签。标签用于发现误放，不提供签名认证。还需验证外部 FIT 各段边界、板上哈希执行、运行中的 root 与 overlay 的实际挂载。A/B 实验镜像没有 sysupgrade 尾部元数据，不能传给原版升级器。现有 fit 不是独立救援系统，尚不能直接采用该布局。

R1 提供 UART shell 和可选隔离 LAN3 只读状态页。设备树关闭 SPI NAND、PCIe、NPU 等节点，未携带修复工具。QEMU 使用通用 virt 的 DT 和提取后的内核与 CPIO，只验证 PID 1 和 BusyBox ip 对 lo 的读取。虚拟平台缺少匹配的初始控制台，不能据此判断板上 UART、网络、bootm 或驱动可用。

## 离线复现

在全新、空的 Linux ARM64 临时目录执行。使用 GNU make、GCC、bison、flex、OpenSSL 开发包、dtc、Python 3、patch、QEMU 和已构建的 ImmortalWrt 主机工具。每次重新打包请换空目录，避免复用旧提取树。不要在源码根目录运行。Makefile 无下载、上传或部署目标。

~~~sh
# SRC 指向本仓库 src 的绝对路径
make -f "$SRC/Makefile" boot-test serial-test
# UB_TAR 是下方上游固定归档的绝对路径
make -f "$SRC/Makefile" UB_TAR="$UB_TAR" u-boot.img.lab
# S 为已编译的固件源码树，L 为其中 linux-6.18.60，F 为原始发布 FIT
export PATH="$S/staging_dir/host/bin:$PATH"
make -f "$SRC/Makefile" S="$S" L="$L" F="$F" smoke
~~~

- [上游 U-Boot 固定归档](https://codeload.github.com/naoki66/XR1710G-http-uboot/tar.gz/ab7fd65100f1f1fb14e1555dcc6a630985b4194a)，使用 xr1710g_defconfig。板级代码沿用 GPL，源码以增量形式提供。
- [固件基线](https://github.com/nijigenCG/ImmortalWrt-for-Gemtek-brightspeed/commit/7c3da86a04e94235e20add4e896d0402e0ea7809)。原始 FIT 和上游源码归档的 SHA-256 固定在 Makefile。不同工具链可能生成不同二进制。
- [离线检查](checks/linux.txt) 和 [初始 A/B 实验镜像摘要](checks/SHA256SUMS)。两轮 FIT 字节相同，干净构建与增量构建的 U-Boot 一致。上游以太网驱动有 8 个未使用函数警告。镜像只保留在本地实验目录，不制作 Release。

## Mac 与 Linux 只读串口工具

Python 3 标准库。可离线运行 `python3 src/xr1710.py replay <日志路径>`。只输出识别的阶段，不回显原始日志。Mac 和 Linux 均以伪终端验证读入、终端属性恢复和零发送。识别结果不授权任何写入。

到场后先确认电平和引脚，适配器只接地线和接收端，不接供电、发送或控制线。打开串口本身可能改变控制线。使用 ports 列出候选端口，listen 显式选定一个端口，默认 115200 8N1、30 秒。尚无一键线刷功能。

[万兆 LAN 恢复问题与离线验证](checks/10g.md)
