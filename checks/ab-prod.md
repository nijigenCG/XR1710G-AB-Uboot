# XR1710G A/B 生产级双槽升级与 R1 Web 救援实机验收

本文记录在已部署永久二级引导 `U-Boot 2026.07-xr-ab-t5`（`bootcmd=xrboot`、`xr_layout=ab1`）的 Gemtek XR1710G 纯 AP 上，完成免串口 A/B 生产级双槽升级、自主健康转正、LuCI 一键升级、手动试用/回滚与 R1 Web 救援镜像落盘的离线与实机验收结果。

## 新增组件

- **生产 CLI `xr-ab`**（[ab_cli.c](../src/ab_cli.c)、[ab_ubi.c](../src/ab_ubi.c)）：静态 ARM64 musl 单文件，支持 `status`、`verify`、`stage`、`switch`、`confirm`、`rollback`、`clear`、`reboot`。
  - 只读状态查询使用 `media_open_ro()`，在 `xr-trial` 持有 `/var/lock/xr-ab.lock` 排他锁期间仍可秒返真实双份 `ubootenv` 与 `fit_a`/`fit_b` 状态；写操作 `media_write()` / `media_reset_data_vol()` 仍强制校验 `lockfd >= 0`。
  - 状态明确区分 `in_trial` 与 `promoted_this_boot`，不放宽 `ab_store.c` / `ab_live.c` 原有事务不变量。
  - `stage` 刷写前验证内嵌 `/rom/etc/xr-ab.pub` Ed25519 签名及 FIT/DTB，随后仅重置并挂载非活动 `data_<other>` UBIFS，通过已审计的 `ab_config()` 迁移 21 项配置并保留 34 个 `uci-defaults` whiteout，写入 `.xr_trial_policy`（`<mode>:<ticket>`）和 `.xr_meta.json`，再调用 `ab_stage()` 完成 FIT 写入、全量回读 SHA-256 与双份环境单次试启动装备。
- **自主健康门控与试运行守护**（[ab_health.c](../src/ab_health.c)、[ab_trial.c](../src/ab_trial.c)）：
  - 在 `auto` 策略下，纯 C 探针持续检验 6 项本机健康位（`SPACE`、`BRIDGE` 三频无线转发、`NPU_OK`、`MANAGEMENT` 有线上联与 `br-lan` IPv4、`SSH_OK`、`LUCI`）及 PID 1 硬件看门狗喂狗，连续健康满 60 秒后自主双份镜像转正并删除 `/overlay/.xr_trial_policy`。
  - 兼容 `trial`（需手动 `confirm`，否则 180 秒自动回滚）与 `witness`（外部签名回执，缺失策略文件时默认 fail-safe 回落至 `witness`）。
  - 每轮原子刷新 `/tmp/xr-trial/state.json` 供 LuCI 实时倒计时。
- **LuCI 原生双槽升级界面**（[luci.xr_ab](../src/luci/luci.xr_ab)、[upgrade.js](../src/luci/upgrade.js)、[menu](../src/luci/luci-app-xr-ab.menu.json)、[acl](../src/luci/luci-app-xr-ab.acl.json)）：
  - 原生 OpenWrt `rpcd` + LuCI view（`admin/system/xr_ab`），使用 `ui.uploadFile` 上传至固定路径 `/tmp/xr-ab-upload.tar`，两步确认（上传验签 → 刷入非活动槽并重启），支持实时 2 秒轮询倒计时、已转正提示、立即转正/回滚/切换备用槽/清理历史试用记录。
- **R1 独立 Web 救援镜像 `fit-r1-web`**（[ab_rescue.c](../src/ab_rescue.c)、[rescue_web.init](../src/rescue_web.init)、[rescue_cgi.sh](../src/rescue_cgi.sh)、[rescue_index.html](../src/rescue_index.html)）：
  - 沿用 `OpenWrt XR1710G-RAM-DIAG` FIT 标签以直接兼容已刷入的 T5 `xrboot`，无需修改 `mtd3` U-Boot。
  - 设备树仅开放 `spi@1fa10000` 下 `partition@700000`（标签 `xr-rescue`，无 `linux,ubi` 自动挂载），其余全部 MTD 分区（`bootloader`/`uenv`/`dsd`/`chainloader`/`reserved_bmt`）均设为 `read-only`，PCIe/Wi-Fi/NPU/WAN/LAN2 全部 `disabled`。
  - 隔离 LAN3 `192.168.255.1:80` 运行 `uhttpd`（显式 `-x /cgi-bin` 与 `</dev/null >/dev/null 2>&1`，规避无串口启动时 `pipe()` 复用 fd 0/1 触发 CGI 502），提供状态查看、验签写槽与切换确认槽。

## 离线测试结果

- `make cli-test`（Host + ARM64 musl 静态二进制）：tar 签名包解析（正常、`./` 前缀、`manifest.json`、缺签名、错校验和）与本机 6 项健康门槛/瞬断重置/双份镜像转正全部通过。
- `make ab-bundle`（`T5=1 PROMOTE=1 PROD=1`）：`-Wall -Wextra -Werror` 零警告；`inspect_fit.py --prod` 校验 1,809 个原路径 + 11 项新增路径/权限/属主/符号链接/4K 对齐/CRC32/SHA256 全通过；`check-t5`、`check-storage`、QEMU R1 冒烟全通过。
- `make rescue-web-test`：`fit-r1-web`（10,477,060 字节，远小于 32 MiB `fit` 卷上限）；DTB 只读分区与外设隔离检查全通过；QEMU 端到端闭环通过 `XR-IP-OK`、`XR-R1-WEB-READY`、`XR-R1-HTTP-OK`、`XR-R1-CGI-OK`、`XR-R1-NEG-OK`。

## 免串口实机验收（`192.168.3.4`）

全程未触碰 `mtd0..3`、`factory` 与 `provisioning`，无需串口介入：

| 验收项目 | 实测结果 | 关键证据 |
|---|---|---|
| 1. `A → B` 自主升级与自动转正 | ✅ 通过 | `xr-ab stage --mode auto --keep-config 1` 写入 `fit_b` 并迁移 `data_b`（34 个 `uci-defaults` whiteout + 7 份配置 SHA-256 逐字节一致）；重启后以 `xr_trial` + `airoha_wdt.trial_arm=1` 启动，健康满 60 秒自动双份转正 `serials=[13,12]`、`confirmed=b`、自动删除 `.xr_trial_policy` |
| 2. 确认槽 B 常规冷启动 | ✅ 通过 | 无 `xr_trial` 参数，`ubi.block=0,fit_b`，`health_mask=287` 全绿，三频 28/30/30 dBm、`dl_ofdma=N`、`npu_tx_band_map=2` |
| 3. `B → A` LuCI `ubus` RPC 对称升级与自动转正 | ✅ 通过 | 通过 `/tmp/xr-ab-upload.tar` + `ubus call luci.xr_ab verify/stage/reboot` 刷入 A 槽；试运行期间 `media_open_ro()` 在 `xr-trial` 持锁时正常返回 `env.valid=true` 与双槽信息；60 秒后自动转正 `serials=[17,18]`、`confirmed=a`、`in_trial=false`、`promoted_this_boot=true`；稳态 `ubus call luci.xr_ab status` 耗时 `0.15s`；7 份配置哈希逐字节一致 |
| 4. 确认槽 A 冷启动 + `switch --mode trial` + `rollback` + `clear` | ✅ 通过 | `luci.xr_ab switch {"mode":"trial"}` 进入 B 槽手动试用态（`policy="trial"`，不自动转正）；执行 `luci.xr_ab rollback` 后由 `xr-trial` 校验消费态并自动重启回滚至 A 槽（`serials=[21,20]`、`confirmed=a, pending=b, tries=0`）；执行 `luci.xr_ab clear` 恢复干净态（`serials=[23,22]`、`agreed=true`） |
| 5. R1 Web 救援卷 `ubi0_5`（`fit`）刷新与回读校验 | ✅ 通过 | `ubiupdatevol /dev/ubi0_5` 写入 `fit-r1-web`（10,477,060 字节），全量回读 SHA-256 `25b7011fa42290a44acb6fe3b44e7055680a7ec814cc7c786cd5355541536ed2` 逐字节一致，`corrupted=0`、`upd_marker=0`、`bad_pebs=0` |

## 已知边界与未破坏性实测项

- **写入中断电 / 强制内核早期 panic 触发硬件看门狗复位**：在唯一生产 AP 上未做破坏性断电/人工 panic 注入（事务原子性与硬件看门狗逻辑已由离线 108 场景测试、T5 `airoha_wdt.trial_arm=1` 及手动 `rollback` 路径验证）。
- **新版 `fit-r1-web` 实机 LAN3 启动**：已在 QEMU 完成完整 HTTP + CGI 正反向闭环验证，且沿用此前已在板上实机验证通过的 `OpenWrt XR1710G-RAM-DIAG` 内核与 LAN3 DSA 驱动架构；本次未强制破坏双槽以触发 U-Boot 兜底进 R1。
- **私钥与私有产物隔离**：签名私钥（`ab.key`、`health.key`）、完整升级包与设备备份仅存于本地 NAS 私有工作目录，不进入 Git 仓库。
