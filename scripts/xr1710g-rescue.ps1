# SPDX-License-Identifier: GPL-2.0-or-later
# XR1710G A/B Dual-Slot One-Click Rescue & Secondary U-Boot Helper (Windows PowerShell 5.1+ / 7+)
# Zero external dependencies. Supports:
#   - Serial-free R1 Web Rescue over isolated LAN3 (http://192.168.255.1)
#   - Safe 1 MiB mtd3 secondary U-Boot partition splice (preserving board 0x0000..0x20FF prefix)
#   - Local release SHA256SUMS verification & ECNT/U-Boot serial recovery cheat sheet

param(
    [Parameter(Position = 0)]
    [ValidateSet("", "status", "boot", "flash", "splice", "verify", "serial", "help")]
    [string]$Command = "",
    [Parameter(Position = 1)]
    [string]$Arg1 = "",
    [Parameter(Position = 2)]
    [string]$Arg2 = "",
    [Parameter(Position = 3)]
    [string]$Arg3 = "",
    [string]$RescueUrl = "http://192.168.255.1"
)

$ErrorActionPreference = "Stop"
# Bypass system HTTP/SOCKS proxies so 192.168.255.1 always talks directly over LAN3
[System.Net.WebRequest]::DefaultWebProxy = [System.Net.GlobalProxySelection]::GetEmptyWebProxy()
$Api = $RescueUrl.TrimEnd('/') + "/cgi-bin/rescue"

function Get-Crc32Hex([byte[]]$Data, [int]$Offset = 0, [int]$Count = -1) {
    if ($Count -lt 0) { $Count = $Data.Length - $Offset }
    $table = New-Object uint32[] 256
    for ($i = 0; $i -lt 256; $i++) {
        [uint32]$c = $i
        for ($j = 0; $j -lt 8; $j++) {
            if (($c -band 1) -ne 0) { $c = 0xEDB88320 -bxor ($c -shr 1) } else { $c = $c -shr 1 }
        }
        $table[$i] = $c
    }
    [uint32]$crc = 0xFFFFFFFF
    $end = $Offset + $Count
    for ($i = $Offset; $i -lt $end; $i++) {
        $crc = $table[($crc -bxor $Data[$i]) -band 0xFF] -bxor ($crc -shr 8)
    }
    return ("{0:x8}" -f ($crc -bxor 0xFFFFFFFF))
}

function Show-Lan3Help {
    Write-Host ""
    Write-Host "[未连接到 R1 救援网页 $RescueUrl]" -ForegroundColor Yellow
    Write-Host "请按以下步骤连接隔离网口（免串口救砖）："
    Write-Host "  1. 用网线直连电脑与 XR1710G 的 LAN3（千兆口），断开其它网口避免冲突。"
    Write-Host "  2. 将电脑有线网卡设为静态 IP：192.168.255.2，子网掩码 255.255.255.0（无需网关/DNS）。"
    Write-Host '     管理员 PowerShell 示例：netsh interface ip set address name="以太网" static 192.168.255.2 255.255.255.0'
    Write-Host "  3. 确认 AP 已进入 R1 Web 救援模式（双槽故障时 U-Boot 自动进入）。"
    Write-Host ""
}

function Test-R1Ping {
    try {
        $r = Invoke-RestMethod -Uri "$Api`?action=ping" -Method Get -TimeoutSec 4
        return ($r.ok -eq $true -and $r.mode -eq "r1-web-rescue")
    } catch {
        return $false
    }
}

function Invoke-R1Status {
    if (-not (Test-R1Ping)) { Show-Lan3Help; return $false }
    Write-Host "=== R1 Web Rescue Connected ($RescueUrl) ===" -ForegroundColor Green
    $st = Invoke-RestMethod -Uri "$Api`?action=status" -Method Get -TimeoutSec 15
    $st | ConvertTo-Json -Depth 6 | Write-Host
    return $true
}

function Invoke-R1Boot([string]$Slot, [bool]$AutoReboot = $true) {
    if ($Slot -ne "a" -and $Slot -ne "b") { Write-Error "Slot must be 'a' or 'b'"; return }
    if (-not (Test-R1Ping)) { Show-Lan3Help; return }
    Write-Host "[1/2] 正在校验槽位 $($Slot.ToUpper()) FIT 完整性并写入双份确认环境..."
    $resp = Invoke-RestMethod -Uri "$Api`?action=boot&slot=$Slot" -Method Post -TimeoutSec 60
    $resp | ConvertTo-Json -Depth 5 | Write-Host
    if ($resp.ok -ne $true) { Write-Error "切换槽位失败，未重启。"; return }
    if ($AutoReboot) {
        Write-Host "[2/2] 正在触发 AP 重启至槽位 $($Slot.ToUpper())..."
        try { Invoke-RestMethod -Uri "$Api`?action=reboot" -Method Post -TimeoutSec 10 | ConvertTo-Json | Write-Host } catch {}
        Write-Host "[DONE] 重启命令已下发，约 30 秒后请恢复常规网络访问 AP。" -ForegroundColor Green
    }
}

function Invoke-R1Flash([string]$Slot, [string]$TarPath, [bool]$AutoReboot = $true) {
    if ($Slot -ne "a" -and $Slot -ne "b") { Write-Error "Slot must be 'a' or 'b'"; return }
    if (-not (Test-Path -LiteralPath $TarPath -PathType Leaf)) { Write-Error "未找到固件包: $TarPath"; return }
    if (-not (Test-R1Ping)) { Show-Lan3Help; return }
    $bytes = [System.IO.File]::ReadAllBytes((Resolve-Path -LiteralPath $TarPath).Path)
    Write-Host "[1/3] 正在上传 $($bytes.Length) 字节到 R1 救援端，执行 Ed25519 验签 + NAND 刷写 + 全量回读（约 30 秒）..."
    $resp = Invoke-RestMethod -Uri "$Api`?action=flash&slot=$Slot" -Method Post `
        -ContentType "application/octet-stream" -Body $bytes -TimeoutSec 180
    $resp | ConvertTo-Json -Depth 5 | Write-Host
    if ($resp.ok -ne $true) { Write-Error "刷写或验签失败，未重启。"; return }
    Write-Host "[2/3] 刷写、全量回读与双份引导环境更新全部成功！" -ForegroundColor Green
    if ($AutoReboot) {
        Write-Host "[3/3] 正在触发 AP 重启至已恢复的槽位 $($Slot.ToUpper())..."
        try { Invoke-RestMethod -Uri "$Api`?action=reboot" -Method Post -TimeoutSec 10 | ConvertTo-Json | Write-Host } catch {}
        Write-Host "[DONE] 救砖完成！约 30 秒后请恢复常规网络连接并访问 AP。" -ForegroundColor Green
    }
}

function Invoke-Splice([string]$OrigPath, [string]$UbootPath, [string]$OutPath) {
    if (-not $OutPath) { $OutPath = "secondary-mtd3-1MiB.bin" }
    $orig = [System.IO.File]::ReadAllBytes((Resolve-Path -LiteralPath $OrigPath).Path)
    $ub   = [System.IO.File]::ReadAllBytes((Resolve-Path -LiteralPath $UbootPath).Path)
    $PREFIX = 0x2100; $SLOT = 0xFDF00; $TOTAL = 0x100000
    if ($orig.Length -lt $PREFIX) { throw "原厂 mtd3 备份过小 ($($orig.Length) 字节)，至少需要 0x2100 (8448) 字节。" }
    if ($ub.Length -lt 4 -or $ub[0] -ne 0xD0 -or $ub[1] -ne 0x0D -or $ub[2] -ne 0xFE -or $ub[3] -ne 0xED) {
        throw "输入的 U-Boot 不是无前缀 FIT 镜像（魔数非 0xd00dfeed）。"
    }
    if ($ub.Length -gt $SLOT) { throw "U-Boot 大小 $($ub.Length) 超出 0xFDF00 ($SLOT) 字节上限。" }

    $buf = New-Object byte[] $TOTAL
    for ($i = 0; $i -lt $TOTAL; $i++) { $buf[$i] = 0xFF }
    [Array]::Copy($orig, 0, $buf, 0, $PREFIX)
    if ($orig.Length -eq $TOTAL) {
        $tailOff = $PREFIX + $ub.Length
        [Array]::Copy($orig, $tailOff, $buf, $tailOff, $TOTAL - $tailOff)
    }
    [Array]::Copy($ub, 0, $buf, $PREFIX, $ub.Length)
    [System.IO.File]::WriteAllBytes($OutPath, $buf)

    $crcAll = Get-Crc32Hex $buf 0 $TOTAL
    $crcPre = Get-Crc32Hex $buf 0 $PREFIX
    $crcSlt = Get-Crc32Hex $buf $PREFIX $SLOT
    $shaAll = (Get-FileHash -LiteralPath $OutPath -Algorithm SHA256).Hash.ToLower()

    Write-Host "[OK] 已生成 1 MiB 二级引导整区镜像: $OutPath ($($buf.Length) bytes)" -ForegroundColor Green
    Write-Host "     SHA-256                 : $shaAll"
    Write-Host "     整区 CRC32 (0x100000)   : $crcAll"
    Write-Host "     原厂前缀 CRC32 (0x2100) : $crcPre"
    Write-Host "     引导区域 CRC32 (0xFDF00): $crcSlt"
    Write-Host ""
    Write-Host "=== ECNT> 串口安全试启动与刷写命令（逐行粘贴并核对 CRC32）==="
    Write-Host "1) RAM 试启动（不写闪存）："
    Write-Host "   loady 0x817FDF00"
    Write-Host "   crc32 0x817FDF00 0x100000   # 预期: $crcAll"
    Write-Host "   crc32 0x817FDF00 0x2100     # 预期: $crcPre"
    Write-Host "   crc32 0x81800000 0xFDF00    # 预期: $crcSlt"
    Write-Host "   bootm 0x81800000"
    Write-Host ""
    Write-Host "2) 确认试启动正常后，重新停在 ECNT> 并再次核对上述三项 CRC32 全匹配后写入："
    Write-Host "   flash erase 0x600000 0x100000"
    Write-Host "   flash write 0x600000 0x100000 0x817FDF00"
    Write-Host "   flash read  0x600000 0x100000 0x82000000"
    Write-Host "   crc32 0x82000000 0x100000   # 必须等于 $crcAll"
    Write-Host "   reset"
}

function Invoke-VerifySums([string]$SumPath) {
    if (-not $SumPath) { $SumPath = "SHA256SUMS" }
    $full = (Resolve-Path -LiteralPath $SumPath).Path
    $dir = Split-Path -Parent $full
    $fail = 0
    foreach ($line in Get-Content -LiteralPath $full) {
        if ($line -match '^\s*([0-9a-fA-F]{64})\s+\*?(.+?)\s*$') {
            $want = $matches[1].ToLower()
            $name = $matches[2]
            $fp = Join-Path $dir $name
            if (-not (Test-Path -LiteralPath $fp)) {
                Write-Host "[MISSING] $name" -ForegroundColor Red; $fail++; continue
            }
            $got = (Get-FileHash -LiteralPath $fp -Algorithm SHA256).Hash.ToLower()
            if ($got -eq $want) { Write-Host "[OK]   $name" -ForegroundColor Green }
            else { Write-Host "[FAIL] $name (got $got != want $want)" -ForegroundColor Red; $fail++ }
        }
    }
    if ($fail -gt 0) { throw "SHA256SUMS 校验失败 ($fail 项异常)" }
}

function Show-SerialCheatSheet {
    Write-Host @"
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
"@
}

switch ($Command) {
    "" {
        while ($true) {
            Write-Host ""
            Write-Host "========================================================"
            Write-Host "  XR1710G 双槽 A/B 一键救砖与引导助手 ($RescueUrl)"
            Write-Host "========================================================"
            Write-Host "  [1] 检查 R1 救援连接并查看双槽 / 引导环境状态（免串口）"
            Write-Host "  [2] 免串口快速切换至完好槽位（A 或 B）并重启"
            Write-Host "  [3] 免串口上传双槽签名固件包 (.tar) 救砖刷入指定槽并重启"
            Write-Host "  [4] 合成 1 MiB 二级 U-Boot 整区镜像（保留原厂 0x2100 前缀）"
            Write-Host "  [5] 校验本地 SHA256SUMS 完整性"
            Write-Host "  [6] 查看 ECNT> / U-Boot> 串口应急救砖命令速查"
            Write-Host "  [0] 退出"
            $c = Read-Host "请选择操作 [0-6]"
            try {
                switch ($c) {
                    "1" { Invoke-R1Status | Out-Null }
                    "2" { $s = Read-Host "目标槽位 (a/b)"; Invoke-R1Boot $s $true }
                    "3" { $s = Read-Host "目标槽位 (a/b)"; $f = Read-Host "双槽签名包 (.tar) 路径"; Invoke-R1Flash $s $f $true }
                    "4" { $o = Read-Host "本机原厂 mtd3 备份路径"; $u = Read-Host "u-boot-xr1710g-ab-t5.bin 路径"; $out = Read-Host "输出路径 [secondary-mtd3-1MiB.bin]"; Invoke-Splice $o $u $out }
                    "5" { $sf = Read-Host "SHA256SUMS 路径 [SHA256SUMS]"; Invoke-VerifySums $sf }
                    "6" { Show-SerialCheatSheet }
                    "0" { return }
                    default { Write-Host "无效选项: $c" }
                }
            } catch {
                Write-Host "[ERROR] $($_.Exception.Message)" -ForegroundColor Red
            }
        }
    }
    "status" { if (-not (Invoke-R1Status)) { exit 1 } }
    "boot"   { Invoke-R1Boot $Arg1 ($Arg2 -ne "0") }
    "flash"  { Invoke-R1Flash $Arg1 $Arg2 ($Arg3 -ne "0") }
    "splice" { Invoke-Splice $Arg1 $Arg2 $Arg3 }
    "verify" { Invoke-VerifySums $Arg1 }
    "serial" { Show-SerialCheatSheet }
    "help"   {
        Write-Host "Usage: .\xr1710g-rescue.ps1 [status | boot <a|b> | flash <a|b> <bundle.tar> | splice <mtd3.bak> <uboot.bin> [out.bin] | verify [SHA256SUMS] | serial]"
    }
}
