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
	fmt.Println("XR1710G   /   Windows 救援 1.0 RC1   /   本机单槽 UBI 2.0")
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
	fmt.Println("内置二级引导、系统及配置校验通过。仅校验请直接回车退出。")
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
	fmt.Println("网卡预设 192.168.255.2/24，另加 192.168.1.10/24 供原厂 TFTP。")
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
	fmt.Println("\n确认后将中断启动并按备份修复差异。需重建 UBI 时会单独确认。")
	if choice("确认使用 "+name+"，输入 RESTORE > ") != "RESTORE" {
		return fmt.Errorf("取消")
	}
	p, e := open(name)
	if e != nil {
		return e
	}
	defer syscall.CloseHandle(p.h)
	s := &session{link: p}
	fmt.Println("现在正常上电，不按 Reset。等待二级启动，已接万兆 LAN（非 WAN） 可先保持原口。")
	viaRAM := false
	if e = s.holdFor(50 * time.Second); e != nil {
		fmt.Println("未能确认二级。先确认没有任何写入作业。原厂 AXON 路径需直连千兆 LAN，电脑加设 192.168.1.10/24。")
		if choice("确认已停机、改接完成，输入 RAM 后按提示上电 > ") != "RAM" {
			return e
		}
		s.buf = ""
		if e = s.ram(slot); e != nil {
			return e
		}
		viaRAM = true
	}
	r := recovery{s: s, slot: slot, fw: image, config: b, confirm: choice, post: postImage, viaRAM: viaRAM}
	return r.run(mode == "1")
}
