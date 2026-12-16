package main

import (
	"bufio"
	"fmt"
	"os"
	"path/filepath"
	"strconv"
	"strings"
	"syscall"
	"time"
	"unsafe"
)

var kernel = syscall.NewLazyDLL("kernel32.dll")
var input = bufio.NewReader(os.Stdin)

type serial struct{ h syscall.Handle }

func (p serial) send(text string) error {
	b := []byte(text)
	var n uint32
	if e := syscall.WriteFile(p.h, b, &n, nil); e != nil {
		return e
	}
	if int(n) != len(b) {
		return fmt.Errorf("串口发送不完整")
	}
	return nil
}
func (p serial) receive() (string, error) {
	var b [1024]byte
	var n uint32
	e := syscall.ReadFile(p.h, b[:], &n, nil)
	return string(b[:n]), e
}
func ports() map[string]bool {
	list := map[string]bool{}
	for i := 1; i <= 256; i++ {
		name := "COM" + strconv.Itoa(i)
		p, _ := syscall.UTF16PtrFromString(name)
		var target [512]uint16
		if r, _, _ := kernel.NewProc("QueryDosDeviceW").Call(uintptr(unsafe.Pointer(p)), uintptr(unsafe.Pointer(&target[0])), 512); r != 0 {
			fmt.Print(name, "  ")
			list[name] = true
		}
	}
	return list
}
func open(name string) (serial, error) {
	path, _ := syscall.UTF16PtrFromString("\\\\.\\" + name)
	h, e := syscall.CreateFile(path, syscall.GENERIC_READ|syscall.GENERIC_WRITE, 0, nil, syscall.OPEN_EXISTING, 0, 0)
	if e != nil {
		return serial{}, e
	}
	// DCB with fBinary, no modem control or software flow control. 115200 8N1.
	dcb := struct {
		Size, Rate, Flags                              uint32
		Reserved, XonLim, XoffLim                      uint16
		Bits, Parity, Stop, Xon, Xoff, Err, EOF, Event byte
		Reserved1                                      uint16
	}{Size: 28, Rate: 115200, Flags: 1, Bits: 8, Xon: 17, Xoff: 19}
	if ok, _, err := kernel.NewProc("SetCommState").Call(uintptr(h), uintptr(unsafe.Pointer(&dcb))); ok == 0 {
		syscall.CloseHandle(h)
		return serial{}, err
	}
	times := [5]uint32{10, 0, 80, 0, 2000}
	if ok, _, err := kernel.NewProc("SetCommTimeouts").Call(uintptr(h), uintptr(unsafe.Pointer(&times))); ok == 0 {
		syscall.CloseHandle(h)
		return serial{}, err
	}
	if ok, _, err := kernel.NewProc("PurgeComm").Call(uintptr(h), 8); ok == 0 {
		syscall.CloseHandle(h)
		return serial{}, err
	}
	return serial{h}, nil
}
func choice(msg string) string {
	fmt.Print(msg)
	line, _ := input.ReadString('\n')
	return strings.TrimSpace(line)
}
func run() error {
	exe, e := os.Executable()
	if e != nil {
		return e
	}
	if e = os.Chdir(filepath.Dir(exe)); e != nil {
		return e
	}
	fmt.Println("XR1710G | UBI 2.0 | 现场救援助手 0.2（实验版）")
	slot, e := slotImage()
	if e != nil {
		return e
	}
	b, e := check()
	if e != nil {
		return e
	}
	fmt.Println("二级 U-Boot、固件 7c3da86a 和本机配置校验通过。仅检查到此为止无需接线。")
	fmt.Println("1  仅校验并退出\n2  串口进入 U-Boot 网页恢复（需要在网页手动选择固件和确认）\n3  原版 Linux 已启动，串口回填本机配置（覆盖现有配置）\n4  原版 Linux 已启动，核对固件与网络、无线配置")
	fmt.Println("5  二级 U-Boot 救援（原厂 AXON → TFTP → RAM → 可选网页）")
	fmt.Println("6  在 Linux 控制台只读核对二级引导")
	mode := choice("选择 [1] > ")
	if mode == "" || mode == "1" {
		return nil
	}
	if mode != "2" && mode != "3" && mode != "4" && mode != "5" && mode != "6" {
		return fmt.Errorf("选项无效")
	}
	fmt.Println("先确认 TTL 电平和引脚。只接 GND、RX、TX。不要连接 VCC。仅限本机直连，断开其它网线。")
	fmt.Print("系统串口：")
	available := ports()
	if len(available) == 0 {
		return fmt.Errorf("未找到 COM 口，请检查 USB 串口驱动")
	}
	name := strings.ToUpper(choice("\n输入端口全名（如 COM5）> "))
	if !available[name] {
		return fmt.Errorf("未识别端口")
	}
	phrase := "CHECK"
	if mode == "2" {
		phrase = "WEB"
	}
	if mode == "3" {
		phrase = "RESTORE"
	}
	if mode == "5" {
		fmt.Println("仅用于这台已部署 UBI 2.0 的 AP。RAM 启动会中断当前启动，旧引导可能同步 factory。确认备份及隔离直连。")
		phrase = "RAM"
	}
	if choice("键入 "+phrase+" 确认 > ") != phrase {
		return fmt.Errorf("已取消")
	}
	port, e := open(name)
	if e != nil {
		return e
	}
	defer syscall.CloseHandle(port.h)
	s := &session{link: port}
	if mode == "5" {
		if e = s.ram(slot); e != nil {
			return e
		}
		fmt.Println("已确认二级 U-Boot 在 RAM 启动并匹配本机 MAC。未修复闪存。")
		fmt.Println("演练请回车停在提示符。仅在二级确实损坏时，输入 SLOT 开启修复页面。")
		if choice("> ") != "SLOT" {
			return nil
		}
		for _, kv := range []string{"recovery_dev_uboot=spi-nand0", "uboot_ofs=0x600000", "recovery_size_uboot=0x100000"} {
			if e = s.ask("printenv "+strings.SplitN(kv, "=", 2)[0], "(?m)^"+kv+"\\r?\\n", short); e != nil {
				return fmt.Errorf("目标分区环境未确认，停止")
			}
			if e = s.wait(prompt, short); e != nil {
				return e
			}
		}
		if e = port.send("http_recovery\r"); e != nil {
			return e
		}
		fmt.Println("已请求网页。电脑改 192.168.255.2/24，打开 http://192.168.255.1/ 。")
		fmt.Println("仅选择 uboot 和", slotFile, "。不得选择 firmware。页面确认后才写入。成功冷启动后用 6 回读验证。")
		return nil
	}
	if mode == "2" {
		fmt.Println("请现在给 AP 正常上电，工具等待指定版本的启动倒计时。若未匹配请按说明使用 Reset 入口。")
		if e = s.hold(); e != nil {
			return e
		}
		if e = port.send("http_recovery\r"); e != nil {
			return e
		}
		fmt.Println("已发送启动网页命令。请通过隔离的千兆口访问 http://192.168.255.1/ ，以实际页面为准。")
		fmt.Println("若必须重刷，仅选择本目录的", firmware, "，确认设备与 UBI 2.0。重建 UBI 将丢失数据。")
		fmt.Println("未上传或刷写。新系统启动完成后重开本工具选 3。")
		return nil
	}
	fmt.Println("请确认原版系统已启动且串口可进入 root 控制台。")
	if e = s.root(); e != nil {
		return e
	}
	if mode == "6" {
		if e = s.slotReadback(); e != nil {
			return fmt.Errorf("未能确认本机二级镜像，不能仅凭超时判断损坏。%w", e)
		}
		fmt.Println("本机 chainloader 有效镜像摘要匹配。")
		return nil
	}
	if mode == "4" {
		if e = s.probe("verify"); e != nil {
			return e
		}
		if e = s.verify("verify"); e != nil {
			return e
		}
		fmt.Println("本机固件、网络与无线配置摘要匹配。仍需实测联网。")
		return nil
	}
	if e = s.restore(b); e != nil {
		return e
	}
	fmt.Println("系统已回填配置，网络与无线文件摘要一致。重启后生效。")
	if choice("键入 REBOOT 立即重启，否则保留当前状态 > ") == "REBOOT" {
		if e = s.wait(rootPrompt, 5*time.Second); e != nil {
			return e
		}
		if e = port.send("reboot\r"); e != nil {
			return e
		}
		fmt.Println("已请求重启，待启动完成后选 4 复核，并检查管理地址与 Wi-Fi。")
	}
	return nil
}
func main() {
	kernel.NewProc("SetConsoleOutputCP").Call(65001)
	if e := run(); e != nil {
		fmt.Println("停止：", e)
		choice("回车退出")
		os.Exit(1)
	}
	choice("回车退出")
}
