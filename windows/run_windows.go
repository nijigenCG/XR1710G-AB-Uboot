package main

import (
	"embed"
	"fmt"
	"strings"
	"syscall"
	"time"
)

//go:embed assets/*
var private embed.FS

func readAsset(name string) ([]byte, error) { return private.ReadFile("assets/" + name) }
func run() error {
	fmt.Println("XR1710G   /   Windows 救援 1.0 RC3   /   恢复本机单槽 UBI 2.0")
	slot, e := slotImage()
	if e != nil {
		return e
	}
	b, e := check()
	if e != nil {
		return e
	}
	image, e := readAsset(firmware)
	if e != nil {
		return e
	}
	ram, e := readAsset(rescueFile)
	if e != nil || !validRescue(ram) {
		return fmt.Errorf("专用 RAM 引导校验失败")
	}
	fmt.Println("RC3 RAM 引导、原二级、系统及配置校验通过。仅校验请直接回车退出。")
	fmt.Println("1   一键恢复整机（按需恢复，可能覆盖后续改动）")
	fmt.Println("2   仅恢复 U-Boot（保留系统和配置）")
	mode := choice("选择 > ")
	if mode == "" {
		return nil
	}
	if mode != "1" && mode != "2" {
		return fmt.Errorf("无此选项")
	}
	fmt.Println("仅限现场隔离直连。请先确认引脚电平，只接 GND/RX/TX。切勿接 VCC。")
	fmt.Println("串口拉起无需网线。如需写入镜像，仍需隔离有线直连 192.168.255.2/24。")
	fmt.Print("串口：")
	available := ports()
	name := ""
	if len(available) == 1 {
		for n := range available {
			name = n
		}
	} else if len(available) > 1 {
		name = strings.ToUpper(choice("输入 COM 号（例如 COM5）> "))
	}
	if !available[name] {
		return fmt.Errorf("未找到指定串口")
	}
	fmt.Println("\n关闭 MobaXterm 的串口会话，确认 " + name + " 空闲。")
	fmt.Println("已在空白 ECNT>：TEST 只传输校验，ECNT 传输并启动恢复。")
	fmt.Println("关机待上电：COLD 串口启动，DIRECT 等待正常二级，TFTP 备用网络启动。")
	fmt.Println("专用 RAM 模式仅适用于空白 ECNT>，先关闭串口会话，必要时仅重插 CH340G 的 USB 再确认端口。")
	fmt.Println("CHECK 仅核验设备和二级，不写入。")
	if mode == "1" {
		fmt.Println("REBUILD 强制恢复单槽，清空全部 UBI，适用于双槽或旧 fit 不可读。")
	} else {
		fmt.Println("REPAIR 仅修复二级，不恢复系统。双槽布局请勿单独降级。")
	}
	raw := strings.ToUpper(choice("输入当前状态，回车取消 > "))
	special := raw == "CHECK" || (raw == "REBUILD" && mode == "1") || (raw == "REPAIR" && mode == "2")
	start, ok := parseStart(raw)
	if special {
		start, ok = raw, true
	}
	if !ok {
		return fmt.Errorf("已取消")
	}
	if start != "TEST" && start != "CHECK" && choice("确认按所选模式恢复，可能写入闪存。输入 RESTORE > ") != "RESTORE" {
		return fmt.Errorf("已取消")
	}
	p, e := open(name)
	if e != nil {
		return fmt.Errorf("%s 打开失败，请关闭占用它的 MobaXterm 或旧救援程序，确认 COM 号。%w", name, e)
	}
	defer syscall.CloseHandle(p.h)
	s := &session{link: p}
	if special {
		if e = s.serialBoot(ram, true, false); e != nil {
			return e
		}
		r := recovery{s: s, slot: slot, fw: image, config: b, confirm: choice, post: postImage, viaRAM: true}
		return r.recoverPrivate(start)
	}
	switch start {
	case "TFTP":
		e = s.ram(slot)
	case "DIRECT":
		fmt.Println("现在正常上电，等待二级启动。")
		e = s.holdFor(90 * time.Second)
	default:
		e = s.serialBoot(slot, start != "COLD", start == "TEST")
	}
	if e != nil || start == "TEST" {
		return e
	}
	r := recovery{s: s, slot: slot, fw: image, config: b, confirm: choice, post: postImage, viaRAM: start != "DIRECT"}
	return r.run(mode == "1")
}
