package main

import (
	"bufio"
	"fmt"
	"os"
	"strconv"
	"strings"
	"syscall"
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
func main() {
	kernel.NewProc("SetConsoleOutputCP").Call(65001)
	if e := run(); e != nil {
		fmt.Println("停止：", e)
		choice("回车退出")
		os.Exit(1)
	}
	choice("回车退出")
}
