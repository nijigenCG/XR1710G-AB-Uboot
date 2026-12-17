# XR1710G 双槽 A/B U-Boot 与免串口救援体系

面向 **Gemtek XR1710G（Airoha AN7581，UBI 2.0）** 的生产级双槽 A/B 无缝升级、60 秒自主健康转正、硬件看门狗自动回滚、LuCI 一键升级界面与独立 R1 Web 救援系统。**已在实机完成全链路免串口验收**，详见 [实机验收报告](checks/ab-prod.md) 与 [完整安装及救砖指南](docs/INSTALL.md)。

## 体系组成

1. **永久二级双槽 U-Boot（`2026.07-xr-ab-t5`）**：不改原厂一级引导 `mtd0..2`，编入 `xrboot` 状态机——单次试启动原子消费（`xr_tries=1→0`）、候选 FIT 全量 SHA-256 验真、硬件看门狗注入（`airoha_wdt.trial_arm=1 watchdog.open_timeout=90`）、试启动失败自动回退稳定槽、双槽不可用自动兜底进入 R1 救援。
2. **Linux 事务内核与自主健康转正（`xr-trial`）**：连续检验 6 项本机健康（Overlay 空间、三频 Wi-Fi 转发、NPU 8 核、有线上联与 IPv4、SSH、LuCI）及 PID 1 看门狗喂狗，满 60 秒自动双份镜像转正；支持 `auto` / `trial` / `witness` 三种策略；封禁旧单槽破坏性写盘入口。
3. **生产 CLI 与 LuCI 一键升级（`xr-ab` + `luci.xr_ab`）**：内嵌 Ed25519 验签公钥（`/rom/etc/xr-ab.pub`），两步验证刷入非活动槽，自动迁移 21 项核心配置及 34 个 `uci-defaults` whiteout，支持 LuCI 页面 **System → A/B Dual-Slot Upgrade** 实时倒计时、一键转正/回滚/切槽/清理。
4. **独立 R1 Web 救援系统（`XR1710G-R1-Web-Rescue.fit`）**：刷入 `ubi0_5`（`fit`），纯 RAM 运行在隔离 **LAN3（`http://192.168.255.1/`）**，DTB 强制锁定 `mtd0..3` 及 `reserved_bmt` 只读并禁用 Wi-Fi/NPU/PCIe，双槽全毁时也能免串口通过网页或一键脚本验签救砖。
5. **跨平台一键救砖脚本**：提供零外部依赖的 [xr1710g-rescue.sh](scripts/xr1710g-rescue.sh)（macOS / Linux）与 [xr1710g-rescue.ps1](scripts/xr1710g-rescue.ps1)（Windows PowerShell），支持免串口 R1 状态诊断、快速切槽、验签重刷以及 1 MiB `mtd3` 原厂前缀安全拼接与 CRC32 核对。

## 快速开始

- **双槽 U-Boot、R1 Web 救援镜像与一键救砖脚本**：前往本仓库 [Releases](https://github.com/nijigenCG/XR1710G-AB-Uboot/releases) 下载。
- **适配双槽 U-Boot 的 Pure-AP 固件（签名 `.tar`）**：前往 [ImmortalWrt-for-Gemtek-brightspeed Releases](https://github.com/nijigenCG/ImmortalWrt-for-Gemtek-brightspeed/releases) 下载 `*-xr1710g-ab1.tar`。
- **安装、迁移与救砖步骤**：完整说明见 [docs/INSTALL.md](docs/INSTALL.md)。

```sh
# 校验下载文件
./scripts/xr1710g-rescue.sh verify SHA256SUMS

# 免串口 R1 一键救砖（直连 LAN3，静态 IP 192.168.255.2/24）
./scripts/xr1710g-rescue.sh
```

## 里程碑记录

- [x] [生产级双槽免串口升级、LuCI 界面与 R1 Web 救援实机验收](checks/ab-prod.md)
- [x] [M2 万兆有线维护及签名转正候选](checks/managed.md)
- [x] [T6 刷写前准备与单槽安全迁移边界](checks/ab-t6.md)
- [x] [T5 试启动集成包与 R1 内存救援](checks/ab-t5.md)
- [x] [T4 本机健康门槛、签名回执与看门狗验证](checks/ab-t4.md)
- [x] [T3 签名准入、挂载核验与配置迁移测试](checks/ab-t3.md)
- [x] [T2 双份环境编解码与 Linux UBI 后端](checks/ab-t2.md)
- [x] [T1 离线事务状态机与 108 场景故障注入](checks/ab-t1.md)
- [x] [万兆 LAN 恢复调研与离线验证](checks/lan-recovery.md) · [10G 分析](checks/10g.md)

## 离线构建与回归测试

在全新、空的 Linux ARM64 临时目录执行（禁止在源码树中构建或提交私钥/设备备份）：

```sh
# 基础状态机与 CLI 离线单测
make -f "$SRC/Makefile" boot-test serial-test cli-test

# 构建二级 U-Boot（基于固定上游源码归档）
make -f "$SRC/Makefile" UB_TAR="$UB_TAR" u-boot.img.lab

# 构建签名生产双槽升级包与 R1 Web 救援镜像（含 QEMU 端到端 HTTP/CGI 测试）
make -f "$SRC/Makefile" T5=1 PROMOTE=1 PROD=1 S="$S" L="$L" F="$F" \
  T5_IMAGE="$T5_IMAGE" LAB_KEY="$LAB_KEY" ab-bundle rescue-web-test
```

- 上游 U-Boot 固定基线：[XR1710G-http-uboot@ab7fd651](https://codeload.github.com/naoki66/XR1710G-http-uboot/tar.gz/ab7fd65100f1f1fb14e1555dcc6a630985b4194a)（`xr1710g_defconfig`，板级代码沿用 GPL）。
- 配套固件基线：[ImmortalWrt-for-Gemtek-brightspeed@7c3da86a](https://github.com/nijigenCG/ImmortalWrt-for-Gemtek-brightspeed/commit/7c3da86a04e94235e20add4e896d0402e0ea7809)。
- 历史单槽工具：面向旧单槽设备的 [Windows 单文件救援助手 1.0 RC2](windows/README.md) 与只读串口日志解析器 [src/xr1710.py](src/xr1710.py)。
- 架构设计参考：[DESIGN.md](DESIGN.md)。
