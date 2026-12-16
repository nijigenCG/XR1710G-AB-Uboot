//go:build netlab

package main

import (
	_ "embed"
	"fmt"
	"strings"
	"syscall"
	"time"
)

//go:embed xrtransfer-ram.fit.lab
var labFIT []byte

func readAsset(string) ([]byte, error) { return nil, fmt.Errorf("诊断版无恢复资产") }

func run() error {
	fmt.Println("XR1710G 万兆传输诊断 3 / 仅传入 RAM 并校验 / 不启动、不刷写")
	fmt.Println("只用于已停在空白 ECNT> 的原厂串口。请先关闭 MobaXterm 会话。")
	available := ports()
	name := strings.ToUpper(choice("输入 COM 号（如 COM3），回车取消 > "))
	if name == "" {
		return nil
	}
	if !available[name] {
		return fmt.Errorf("未找到指定串口")
	}
	if choice("确认已停在 ECNT>，输入 RAM > ") != "RAM" {
		return nil
	}
	p, e := open(name)
	if e != nil {
		return e
	}
	defer syscall.CloseHandle(p.h)
	time.Sleep(750 * time.Millisecond) // Let the CH340 settle before the first identity read.
	s := session{link: p}
	if e = s.netLab(labFIT); e != nil {
		return e
	}
	fmt.Println("RAM 校验通过，889794 字节，CRC32 1565f1d1。已停在 ECNT>。")
	fmt.Println("关闭本工具后用串口终端继续。此镜像是裸 FIT，启动地址 0x81800000。")
	return nil
}
