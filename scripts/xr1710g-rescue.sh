#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# XR1710G A/B Dual-Slot One-Click Rescue & Secondary U-Boot Helper (macOS / Linux)
# Supports:
#   1. Serial-free R1 Web Rescue over isolated LAN3 (http://192.168.255.1)
#   2. Safe 1 MiB mtd3 secondary U-Boot partition splice (preserving board 0x0000..0x20FF prefix)
#   3. Local release SHA256SUMS verification & ECNT/U-Boot serial command cheat sheet

set -euo pipefail

RESCUE_URL="${RESCUE_URL:-http://192.168.255.1}"
API="${RESCUE_URL%/}/cgi-bin/rescue"

need_cmd() {
	command -v "$1" >/dev/null 2>&1 || {
		echo "[ERROR] Missing required command: $1" >&2
		exit 1
	}
}

print_lan3_help() {
	cat <<'EOF'

[未连接到 R1 救援网页 http://192.168.255.1]
请按以下步骤连接隔离网口（免串口救砖）：
  1. 用网线直连电脑与 XR1710G 的 LAN3（千兆口），断开其它网口避免冲突。
  2. 给电脑有线网卡手动配置静态 IP：192.168.255.2，子网掩码 255.255.255.0（无需网关/DNS）。
     - macOS 示例：sudo ifconfig enX 192.168.255.2 netmask 255.255.255.0 up
     - Linux 示例：sudo ip addr add 192.168.255.2/24 dev eth0 && sudo ip link set eth0 up
  3. 确认 AP 已进入 R1 Web 救援模式（双槽不可用时 U-Boot 自动进入，或串口执行 bootm/run boot_r1）。
EOF
}

r1_ping() {
	need_cmd curl
	local out
	out="$(curl --noproxy '*' -fsS --connect-timeout 3 --max-time 6 "${API}?action=ping" 2>/dev/null || true)"
	grep -Eq '"ok"[[:space:]]*:[[:space:]]*true' <<<"$out" && [[ "$out" == *'r1-web-rescue'* ]]
}

pretty_json() {
	if command -v python3 >/dev/null 2>&1; then
		python3 -c 'import json,sys; d=json.load(sys.stdin); print(json.dumps(d, indent=2, ensure_ascii=False))' 2>/dev/null || cat
	else
		cat
	fi
}

cmd_status() {
	need_cmd curl
	if ! r1_ping; then
		print_lan3_help
		return 1
	fi
	echo "=== R1 Web Rescue Connected (${RESCUE_URL}) ==="
	local st
	st="$(curl --noproxy '*' -fsS --connect-timeout 5 --max-time 15 "${API}?action=status")"
	printf '%s\n' "$st" | pretty_json
}

cmd_boot() {
	local slot="${1:-}"
	local auto_reboot="${2:-1}"
	if [[ "$slot" != "a" && "$slot" != "b" ]]; then
		echo "[ERROR] Slot must be 'a' or 'b'" >&2
		return 1
	fi
	need_cmd curl
	if ! r1_ping; then
		print_lan3_help
		return 1
	fi
	local SLOT_UP
	SLOT_UP="$(printf '%s' "$slot" | tr ab AB)"
	echo "[1/2] 正在校验槽位 ${SLOT_UP} FIT 完整性并写入双份确认环境..."
	local resp
	resp="$(curl --noproxy '*' -fsS --connect-timeout 5 --max-time 60 -X POST "${API}?action=boot&slot=${slot}")"
	printf '%s\n' "$resp" | pretty_json
	if ! grep -Eq '"ok"[[:space:]]*:[[:space:]]*true' <<<"$resp"; then
		echo "[ERROR] 切换槽位失败，未重启。" >&2
		return 1
	fi
	if [[ "$auto_reboot" == "1" ]]; then
		echo "[2/2] 正在触发 AP 重启至槽位 ${SLOT_UP}..."
		curl --noproxy '*' -fsS --connect-timeout 5 --max-time 10 -X POST "${API}?action=reboot" | pretty_json || true
		echo "[DONE] 重启命令已下发，约 30 秒后请改回常规网络访问 AP。"
	fi
}

cmd_flash() {
	local slot="${1:-}"
	local tarfile="${2:-}"
	local auto_reboot="${3:-1}"
	if [[ "$slot" != "a" && "$slot" != "b" ]]; then
		echo "[ERROR] Slot must be 'a' or 'b'" >&2
		return 1
	fi
	if [[ -z "$tarfile" || ! -f "$tarfile" ]]; then
		echo "[ERROR] Firmware bundle .tar not found: ${tarfile}" >&2
		return 1
	fi
	need_cmd curl
	need_cmd tar
	echo "[0/3] 检查本地双槽包结构: ${tarfile}"
	local members
	members="$(tar -tf "$tarfile" 2>/dev/null || true)"
	if ! grep -Eq "^(\./)?fit_${slot}$" <<<"$members" || ! grep -Eq "^(\./)?fit_${slot}\.sig$" <<<"$members"; then
		echo "[ERROR] 该包缺少 fit_${slot} 或 fit_${slot}.sig，不是有效的 XR1710G 双槽签名包。" >&2
		return 1
	fi
	if ! r1_ping; then
		print_lan3_help
		return 1
	fi
	echo "[1/3] 正在上传 $(wc -c < "$tarfile" | tr -d ' ') 字节到 R1 救援端，执行 Ed25519 验签 + NAND 刷写 + 全量回读..."
	local resp
	resp="$(curl --noproxy '*' -fsS --connect-timeout 10 --max-time 180 -X POST \
		-H 'Content-Type: application/octet-stream' \
		--data-binary "@${tarfile}" \
		"${API}?action=flash&slot=${slot}")"
	printf '%s\n' "$resp" | pretty_json
	if ! grep -Eq '"ok"[[:space:]]*:[[:space:]]*true' <<<"$resp"; then
		echo "[ERROR] 刷写或验签失败，未重启。" >&2
		return 1
	fi
	echo "[2/3] 刷写、全量回读与双份引导环境更新全部成功！"
	if [[ "$auto_reboot" == "1" ]]; then
		local SLOT_UP
		SLOT_UP="$(printf '%s' "$slot" | tr ab AB)"
		echo "[3/3] 正在触发 AP 重启至已恢复的槽位 ${SLOT_UP}..."
		curl --noproxy '*' -fsS --connect-timeout 5 --max-time 10 -X POST "${API}?action=reboot" | pretty_json || true
		echo "[DONE] 救砖完成！约 30 秒后请恢复常规网络连接并访问 AP。"
	fi
}

cmd_splice() {
	local orig="${1:-}"
	local uboot="${2:-}"
	local out="${3:-secondary-mtd3-1MiB.bin}"
	if [[ -z "$orig" || ! -f "$orig" || -z "$uboot" || ! -f "$uboot" ]]; then
		echo "Usage: $0 splice <orig-mtd3-backup.bin> <u-boot-xr1710g-ab-t5.bin> [out-1mib.bin]" >&2
		return 1
	fi
	need_cmd python3
	python3 - "$orig" "$uboot" "$out" <<'PY'
import hashlib, pathlib, sys, zlib

orig = pathlib.Path(sys.argv[1]).read_bytes()
ub   = pathlib.Path(sys.argv[2]).read_bytes()
outp = pathlib.Path(sys.argv[3])

PREFIX_LEN = 0x2100
SLOT_LEN   = 0xFDF00
TOTAL_LEN  = 0x100000

if len(orig) < PREFIX_LEN:
    sys.exit(f"[ERROR] 原厂 mtd3 备份过小 ({len(orig)} 字节)，至少需要 0x2100 (8448) 字节。")
if ub[:4] != b"\xd0\x0d\xfe\xed":
    sys.exit("[ERROR] 输入的 U-Boot 不是无前缀 FIT 镜像（魔数非 0xd00dfeed）。")
if len(ub) > SLOT_LEN:
    sys.exit(f"[ERROR] U-Boot 大小 {len(ub)} 超出 0xFDF00 ({SLOT_LEN}) 字节上限。")

buf = bytearray(b"\xff" * TOTAL_LEN)
buf[:PREFIX_LEN] = orig[:PREFIX_LEN]
if len(orig) == TOTAL_LEN:
    buf[PREFIX_LEN + len(ub):] = orig[PREFIX_LEN + len(ub):]
buf[PREFIX_LEN:PREFIX_LEN + len(ub)] = ub
outp.write_bytes(buf)

crc_all    = zlib.crc32(buf) & 0xffffffff
crc_prefix = zlib.crc32(buf[:PREFIX_LEN]) & 0xffffffff
crc_slot   = zlib.crc32(buf[PREFIX_LEN:]) & 0xffffffff
sha_all    = hashlib.sha256(buf).hexdigest()

print(f"[OK] 已生成 1 MiB 二级引导整区镜像: {outp} ({len(buf)} bytes)")
print(f"     SHA-256                 : {sha_all}")
print(f"     整区 CRC32 (0x100000)   : {crc_all:08x}")
print(f"     原厂前缀 CRC32 (0x2100) : {crc_prefix:08x}")
print(f"     引导区域 CRC32 (0xFDF00): {crc_slot:08x}")
print()
print("=== ECNT> 串口安全试启动与刷写命令（请逐行粘贴并核对 CRC32）===")
print("1) 先在 RAM 试启动（不写闪存）：")
print("   loady 0x817FDF00")
print(f"   # 通过 YMODEM 发送 {outp.name}")
print(f"   crc32 0x817FDF00 0x100000   # 预期: {crc_all:08x}")
print(f"   crc32 0x817FDF00 0x2100     # 预期: {crc_prefix:08x}")
print(f"   crc32 0x81800000 0xFDF00    # 预期: {crc_slot:08x}")
print("   bootm 0x81800000            # 确认能进入 U-Boot 2026.07-xr-ab-t5")
print()
print("2) 确认 RAM 试启动无误后，重新停在 ECNT> 并校验上述三项 CRC32 全匹配，再持久写入 mtd3：")
print("   flash erase 0x600000 0x100000")
print("   flash write 0x600000 0x100000 0x817FDF00")
print("   flash read  0x600000 0x100000 0x82000000")
print(f"   crc32 0x82000000 0x100000   # 必须等于 {crc_all:08x}！不等则切勿断电，立刻重刷原厂备份")
print("   reset")
PY
}

cmd_verify() {
	local sumfile="${1:-SHA256SUMS}"
	if [[ ! -f "$sumfile" ]]; then
		echo "[ERROR] SHA256SUMS file not found: $sumfile" >&2
		return 1
	fi
	local dir
	dir="$(cd "$(dirname "$sumfile")" && pwd)"
	local base
	base="$(basename "$sumfile")"
	echo "=== 校验本地文件完整性 (${sumfile}) ==="
	if command -v sha256sum >/dev/null 2>&1; then
		(cd "$dir" && sha256sum -c "$base")
	elif command -v shasum >/dev/null 2>&1; then
		(cd "$dir" && shasum -a 256 -c "$base")
	else
		echo "[ERROR] Neither sha256sum nor shasum found." >&2
		return 1
	fi
}

print_serial_cheatsheet() {
	cat <<'EOF'
=== ECNT> / U-Boot> 串口应急救砖速查 ===
[1] 从原厂一级 ECNT> 纯 RAM 拉起双槽 U-Boot（不改闪存）：
    loady 0x81800000
    # YMODEM 发送 u-boot-xr1710g-ab-t5.bin (906050 字节)
    bootm 0x81800000

[2] 在二级 U-Boot> 强制启动独立 R1 Web 救援系统（之后用本脚本免串口刷机）：
    ubi part ubi
    ubi read 0x81800000 fit
    bootm 0x81800000#config-1

[3] 在二级 U-Boot> 手动强制进入槽位 A（不写环境）：
    ubi part ubi
    ubi read 0x81800000 fit_a
    setenv bootargs console=ttyS0,115200 earlycon ubi.block=0,fit_a root=/dev/fit0 rootwait fstools_overlay_name=data_a
    bootm 0x81800000#config-1

[4] 在二级 U-Boot> 退回原厂旧单槽系统（若保留了 legacy_fit）：
    ubi part ubi
    ubi read 0x81800000 legacy_fit
    bootm 0x81800000#config-1
EOF
}

interactive_menu() {
	while true; do
		cat <<EOF

========================================================
  XR1710G 双槽 A/B 一键救砖与引导助手 (${RESCUE_URL})
========================================================
  [1] 检查 R1 救援连接并查看双槽 / 引导环境状态（免串口）
  [2] 免串口快速切换至完好槽位（A 或 B）并重启
  [3] 免串口上传双槽签名固件包 (.tar) 救砖刷入指定槽并重启
  [4] 合成 1 MiB 二级 U-Boot 整区镜像（保留原厂 0x2100 前缀）
  [5] 校验本地 SHA256SUMS 完整性
  [6] 查看 ECNT> / U-Boot> 串口应急救砖命令速查
  [0] 退出
EOF
		read -r -p "请选择操作 [0-6]: " choice
		case "$choice" in
			1) cmd_status || true ;;
			2)
				read -r -p "请输入要切换启动的目标槽位 (a/b): " s
				cmd_boot "$s" 1 || true
				;;
			3)
				read -r -p "请输入目标刷写槽位 (a/b): " s
				read -r -p "请输入双槽签名升级包 (.tar) 路径: " f
				cmd_flash "$s" "$f" 1 || true
				;;
			4)
				read -r -p "请输入本机原厂 mtd3 备份路径: " o
				read -r -p "请输入 u-boot-xr1710g-ab-t5.bin 路径: " u
				read -r -p "请输入输出文件路径 [secondary-mtd3-1MiB.bin]: " out
				cmd_splice "$o" "$u" "${out:-secondary-mtd3-1MiB.bin}" || true
				;;
			5)
				read -r -p "请输入 SHA256SUMS 路径 [SHA256SUMS]: " sf
				cmd_verify "${sf:-SHA256SUMS}" || true
				;;
			6) print_serial_cheatsheet ;;
			0) exit 0 ;;
			*) echo "无效选项: $choice" ;;
		esac
	done
}

case "${1:-}" in
	"") interactive_menu ;;
	status) shift; cmd_status "$@" ;;
	boot) shift; cmd_boot "$@" ;;
	flash) shift; cmd_flash "$@" ;;
	splice) shift; cmd_splice "$@" ;;
	verify) shift; cmd_verify "$@" ;;
	serial) print_serial_cheatsheet ;;
	-h|--help|help)
		cat <<EOF
Usage: $0 [command]
  (no args)                                 Interactive rescue menu
  status                                    Query R1 Web Rescue status (${RESCUE_URL})
  boot <a|b> [reboot:1|0]                   Confirm existing slot A/B via R1 and reboot
  flash <a|b> <bundle.tar> [reboot:1|0]     Verify & flash signed dual-slot .tar via R1
  splice <mtd3.bak> <uboot.bin> [out.bin]   Splice 1 MiB mtd3 preserving board 0x2100 prefix
  verify [SHA256SUMS]                       Verify local release checksums
  serial                                    Print ECNT>/U-Boot> serial recovery commands
Env: RESCUE_URL=http://192.168.255.1
EOF
		;;
	*)
		echo "[ERROR] Unknown command: $1 (use --help)" >&2
		exit 1
		;;
esac
