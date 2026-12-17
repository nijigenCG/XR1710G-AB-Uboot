# XR1710G 双槽 A/B U-Boot、固件与 R1 Web 救援安装及救砖指南

本指南适用于 **Gemtek XR1710G（Airoha AN7581，UBI 2.0 布局）**，覆盖：
1. **首次从单槽 OpenWrt/ImmortalWrt 迁移至双槽 A/B + R1 Web 救援**；
2. **日常免串口 LuCI / CLI 一键双槽升级与自动回滚**；
3. **免串口 R1 一键救砖脚本与串口兜底恢复**；
4. **回退原厂单槽路径与自编译签名说明**。

> **安全红线**：整个流程**严禁修改** `mtd0`（`bootloader`）、`mtd1`（`uenv`）、`mtd2`（`dsd`）、`factory` 与 `provisioning`。操作前务必先完成全分区备份并校验哈希。

---

## 一、发布组件对照

体系由两个仓库协同发布，**公私钥严格分离**（仓库和 Release 仅含 Ed25519 验签公钥，绝不包含签名私钥或个人配置）：

| 仓库 / Release | 产物 | 用途 |
|---|---|---|
| `XR1710G-AB-Uboot` | `u-boot-xr1710g-ab-t5.bin` | 无前缀二级双槽 U-Boot（906,050 B，含 `xrboot`、单次试启动、SHA-256 验真与看门狗注入） |
| `XR1710G-AB-Uboot` | `XR1710G-R1-Web-Rescue.fit` | 独立 R1 Web 救援镜像（10.0 MiB，刷入 `ubi0_5` `fit`，隔离 LAN3 `192.168.255.1`） |
| `XR1710G-AB-Uboot` | `xr1710g-rescue.sh` / `.ps1` | macOS / Linux / Windows 一键救砖、状态查询与 `mtd3` 安全拼接脚本 |
| `XR1710G-AB-Uboot` | `xr-ab.pub` / `xr-ab-pubkey.pem` | 官方发布验签 Ed25519 公钥 |
| `ImmortalWrt-for-Gemtek-brightspeed` | `immortalwrt-...-xr1710g-ab1.tar` | 适配双槽 U-Boot 的 Pure-AP 签名升级包（内含 `manifest.json`、`fit_a/b` + `.sig`、内置 `xr-ab` 与 LuCI 升级页） |
| `ImmortalWrt-for-Gemtek-brightspeed` | `xr-ab-aarch64-static` | 静态编译的 ARM64 `xr-ab` 工具（用于首次升级引导） |

下载后请先校验哈希：
```sh
./xr1710g-rescue.sh verify SHA256SUMS
```

---

## 二、首次安装：从单槽 UBI 2.0 迁移到双槽 A/B

> 仅首次迁移需要 3.3V USB-TTL 串口（115200 8N1，只接 GND/RX/TX，不接 VCC）。迁移完成后，日常所有固件升级、切槽、回滚和 R1 救砖均**不再需要串口**。

### 第 1 步：完整备份当前单槽设备（必须）

在当前正常运行的 OpenWrt / ImmortalWrt 中通过 SSH 备份并下载到电脑：

```sh
mkdir -p /tmp/xr-backup
cat /proc/mtd > /tmp/xr-backup/mtd.txt
ubinfo -a > /tmp/xr-backup/ubinfo.txt
# 备份 mtd0..3（含原厂一级引导与 1 MiB 二级引导整区）
for i in 0 1 2 3; do dd if=/dev/mtd$i of=/tmp/xr-backup/mtd$i.bin bs=65536; done
# 备份校准卷、旧系统与配置
cat /dev/ubi0_3 > /tmp/xr-backup/factory.bin
cat /dev/ubi0_127 > /tmp/xr-backup/provisioning.bin 2>/dev/null || true
sysupgrade -b /tmp/xr-backup/config-backup.tar.gz
sha256sum /tmp/xr-backup/* > /tmp/xr-backup/SHA256SUMS
```

确认 `/tmp/xr-backup/mtd3.bin` 大小为 **1,048,576 字节（1 MiB）** 并已安全拷贝离线保存。

### 第 2 步：安全合成 1 MiB 二级 U-Boot（保留本机原厂 `0x2100` 前缀）

原厂一级引导 `ECNT>` 启动命令为 `flash read 0x602100 0x0FDF00 $loadaddr; bootm`。直接裸刷无前缀镜像会抹掉 `0x600000..0x6020FF` 的原厂前缀。使用脚本自动拼接并计算三段 CRC32：

```sh
# macOS / Linux
./xr1710g-rescue.sh splice mtd3.bin u-boot-xr1710g-ab-t5.bin secondary-mtd3-1MiB.bin

# Windows PowerShell
.\xr1710g-rescue.ps1 splice mtd3.bin u-boot-xr1710g-ab-t5.bin secondary-mtd3-1MiB.bin
```

### 第 3 步：在 `ECNT>` 先 RAM 试启动验真，再刷写 `mtd3`（`0x600000`）

1. 接上串口重启，按空格打断第一级启动停在 `ECNT>`。
2. 按上一步脚本输出的命令，先执行 `loady 0x817FDF00` 通过 YMODEM 发送 `secondary-mtd3-1MiB.bin`，核对整区 / 前缀 / 引导区**三项 CRC32 全部匹配**。
3. 执行 `bootm 0x81800000` 并立即按空格打断二级启动，核实 `version` 显示 `U-Boot 2026.07-xr-ab-t5` 且 `help xrboot` 存在。
4. 重启再次停在 `ECNT>`，重新 `loady` 并二次核对三项 CRC32 后，按脚本提示执行：
   ```text
   flash erase 0x600000 0x100000
   flash write 0x600000 0x100000 0x817FDF00
   flash read  0x600000 0x100000 0x82000000
   crc32 0x82000000 0x100000   # 必须与整区预期 CRC32 完全一致！
   reset
   ```
   > 此时尚未改动 `bootcmd`，设备仍会按默认路径启动原有单槽系统，零风险过渡。

### 第 4 步：规划并创建双槽 UBI 卷布局（`ubi0`，LEB = 126,976 B）

在保留 `ubootenv`（1）、`ubootenv2`（2）、`factory`（3）、`provisioning`（127）和原 `fit`（0）的前提下，缩小旧 `rootfs_data`（4）后建立以下固定 ID 与尺寸的卷（已实机验证零坏块、保留 64 LEB 富余空间）：

| 卷 ID | 卷名 | 类型 | LEB 数 | 近似容量 | 用途 |
|---:|---|---|---:|---:|---|
| 0 | `legacy_fit` | dynamic | 原尺寸 | ~21 MiB | 原单槽系统（由原 `fit` 改名保留，可作最终退路） |
| 1 / 2 | `ubootenv` / `ubootenv2` | dynamic | 9 × 2 | 1.1 MiB × 2 | 双份冗余 U-Boot 环境 |
| 3 | `factory` | dynamic | 原尺寸 | 原厂 | 射频校准（**绝不修改**） |
| 4 | `rootfs_data` | dynamic | 256 | ~31 MiB | 兼容旧单槽的精简配置卷 |
| 5 | `fit` | **static** | 265 | ~32 MiB | 独立 **R1 Web 救援镜像** |
| 6 / 7 | `fit_a` / `data_a` | static / dynamic | 529 / 793 | 64 / 96 MiB | **槽位 A** 系统与配置卷 |
| 8 / 9 | `fit_b` / `data_b` | static / dynamic | 529 / 793 | 64 / 96 MiB | **槽位 B** 系统与配置卷 |
| 127 | `provisioning` | dynamic | 原尺寸 | 原厂 | 设备配置区（**绝不修改**） |

> 提示：由于无法直接缩小已挂载的 `rootfs_data`，建议先通过 `ECNT>` 或 `U-Boot>` 启动纯 RAM 镜像（如 `XR1710G-R1-Web-Rescue.fit` 或维护 RAM 镜像）离线重建卷 4–9，并用 `ubirename /dev/ubi0 fit legacy_fit r_stage fit` 原子切名。

参考创建与写入命令（将双槽升级包解出的 `fit_a`、`fit_b` 与 `XR1710G-R1-Web-Rescue.fit` 写入对应静态卷）：
```sh
ubimkvol /dev/ubi0 -n 5 -N r_stage -t static  -S 265
ubimkvol /dev/ubi0 -n 6 -N fit_a   -t static  -S 529
ubimkvol /dev/ubi0 -n 7 -N data_a  -t dynamic -S 793
ubimkvol /dev/ubi0 -n 8 -N fit_b   -t static  -S 529
ubimkvol /dev/ubi0 -n 9 -N data_b  -t dynamic -S 793

ubiupdatevol /dev/ubi0_5 XR1710G-R1-Web-Rescue.fit
ubiupdatevol /dev/ubi0_6 fit_a
ubiupdatevol /dev/ubi0_8 fit_b
ubirename /dev/ubi0 fit legacy_fit r_stage fit
```

### 第 5 步：启用双槽引导（`xr_layout=ab1`）

先在二级 `U-Boot>` 手动验证槽位 A 能正常启动，再写入并双份保存：
```text
setenv xr_layout ab1
setenv xr_confirmed a
setenv bootcmd xrboot
saveenv
saveenv
reset
```
重启后设备自动从槽位 A 启动，LuCI 中即可看到 **System → A/B Dual-Slot Upgrade**，至此永久告别串口！

---

## 三、日常免串口升级、切槽与更新 R1

### 方式 A：LuCI 网页一键升级（推荐）
1. 打开路由器 LuCI → **System → A/B Dual-Slot Upgrade**。
2. 选择升级后转正策略（默认：**健康满 60 秒自动转正，异常自动回滚**）与是否保留配置（默认勾选）。
3. 点击 **上传并校验双槽升级包**，选择官方签名的 `immortalwrt-...-xr1710g-ab1.tar`。
4. 弹窗核对目标槽位、版本与 SHA-256 后点击 **确认刷写非活动槽并重启**。
5. 设备重启进入新槽试运行（当前稳定槽全程未动）：
   - 若 6 项本机健康（挂载/空间/三频转发/NPU/有线上联/SSH/LuCI）与硬件看门狗连续健康满 60 秒，自动双份转正为永久槽；
   - 若新固件卡死、断网、丢无线或超时，看门狗/试运行守护自动回滚至原稳定槽。

### 方式 B：SSH 命令行（`xr-ab`）
```sh
xr-ab status                                               # 查看双槽、环境与实时健康
xr-ab verify /tmp/immortalwrt-...-ab1.tar                  # 仅验签与校验 FIT/DTB
xr-ab stage /tmp/immortalwrt-...-ab1.tar --mode auto --keep-config 1
xr-ab reboot                                               # 重启进入试运行并自动转正

# 其它常用操作
xr-ab switch --mode trial                                  # 切至备用槽手动试用
xr-ab confirm                                              # 试运行期间立即转正
xr-ab rollback                                             # 试运行期间立即回滚
xr-ab clear                                                # 清理历史失败试用记录
```

### 更新 R1 Web 救援卷（无需重启、不中断 Wi-Fi）
```sh
# 上传 XR1710G-R1-Web-Rescue.fit 至 /tmp/ 并核对 SHA-256 后：
ubiupdatevol /dev/ubi0_5 /tmp/XR1710G-R1-Web-Rescue.fit
cat /dev/ubi0_5 | sha256sum   # 核对与发布的 SHA256SUMS 一致
rm -f /tmp/XR1710G-R1-Web-Rescue.fit
```

---

## 四、一键救砖指南

### 场景 1：双槽异常、无法进系统（免串口，使用 R1 Web 救援）
当 A/B 均启动失败或环境损坏时，二级 U-Boot `xrboot` 会自动引导 `ubi0_5` 中的 **R1 Web 救援系统**：
1. 用网线将电脑直连 AP 的 **LAN3 千兆口**。
2. 给电脑有线网卡设置静态 IP：`192.168.255.2 / 255.255.255.0`（不设网关/DNS）。
3. **方法一（一键脚本）**：
   ```sh
   # macOS / Linux（交互式菜单，或直接传子命令）
   ./xr1710g-rescue.sh
   ./xr1710g-rescue.sh status
   ./xr1710g-rescue.sh boot a                                      # 直接切回完好槽 A
   ./xr1710g-rescue.sh flash a immortalwrt-...-xr1710g-ab1.tar     # 验签重刷槽 A 并重启

   # Windows PowerShell
   .\xr1710g-rescue.ps1
   .\xr1710g-rescue.ps1 flash a .\immortalwrt-...-xr1710g-ab1.tar
   ```
4. **方法二（浏览器直接操作）**：访问 `http://192.168.255.1/`，在极简网页上点击切换槽位或上传 `.tar` 签名包重刷。

### 场景 2：误刷破坏 `mtd3` 二级引导（串口兜底）
只要未动原厂一级引导 `mtd0..2`，随时可用串口停在 `ECNT>`：
- 运行 `./xr1710g-rescue.sh serial` 查看完整速查命令；
- 通过 `loady 0x81800000` 发送 `u-boot-xr1710g-ab-t5.bin` 并 `bootm 0x81800000` 从 RAM 拉起二级 U-Boot，或用原厂备份 `mtd3.bin` 恢复 `0x600000`。

---

## 五、回退原厂单槽

如保留了 `legacy_fit`（卷 0）与原厂 `mtd3.bin`：
1. 在 `U-Boot>` 中将 `legacy_fit` 改回 `fit` 或临时从 `legacy_fit` 启动；
2. 清除 `xr_layout`/`xr_confirmed` 并恢复原 `bootcmd`（或通过 `ECNT>` 刷回原 `mtd3.bin`）。

---

## 六、自编译与自定义签名密钥

- 本发布包使用项目维护者的私有 Ed25519 私钥签名，对应公钥（`xr-ab.pub`）已固化在固件 `/rom/etc/xr-ab.pub` 与 R1 救援镜像 `/etc/xr-ab.pub` 中。
- 如需自行编译并完全掌控信任根，可在 Linux ARM64 环境下生成自己的密钥对并通过 `src/Makefile` 构建：
  ```sh
  openssl genpkey -algorithm ED25519 -out ab.key
  openssl genpkey -algorithm ED25519 -out health.key
  openssl pkey -in ab.key -pubout -outform DER | tail -c 32 > xr-ab.pub
  openssl pkey -in health.key -pubout -out xr-health.pub
  make -f "$SRC/Makefile" T5=1 PROMOTE=1 PROD=1 S="$S" L="$L" F="$F" T5_IMAGE="$T5_IMAGE" LAB_KEY="$PWD/ab.key" ab-bundle rescue-web-test
  ```
- **请务必离线妥善保管你的 `ab.key`**：后续升级包必须由同一把私钥签名，设备内的 `/rom/etc/xr-ab.pub` 才会放行。
