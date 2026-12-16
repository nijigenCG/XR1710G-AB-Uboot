package main

import (
	"bytes"
	"encoding/binary"
	"encoding/hex"
	"fmt"
	"hash/crc32"
	"net"
	"os"
	"regexp"
	"strings"
	"time"
)

const slotFile = "xr1710g-chainloader-slot.bin"
const slotSize = 908722
const slotSHA = "44e8911c55d3e8f2a8be1befb8a8d892047780ab46850057949a661ec2e45953"
const hostIP = "192.168.1.10"
const boardIP = "192.168.1.1"

func slotImage() ([]byte, error) {
	b, e := readAsset(slotFile)
	if e != nil {
		return nil, e
	}
	if len(b) != slotSize || sum(b) != slotSHA || binary.BigEndian.Uint32(b) != 0x27051956 ||
		binary.BigEndian.Uint32(b[0x2100:]) != 0xd00dfeed || binary.BigEndian.Uint32(b[0x2104:]) != slotSize-0x2100 {
		return nil, fmt.Errorf("二级引导镜像损坏或型号错误")
	}
	return b, nil
}

// Only answer one exact octet-mode RRQ from the isolated board. No filesystem
// lookup, WRQ, option negotiation or wildcard interfaces. RFC 1350 blocks.
func allowedRRQ(p []byte) bool {
	f := bytes.Split(p, []byte{0})
	return len(f) >= 4 && len(f[0]) == 0 && string(f[1]) == "\x01"+slotFile && strings.EqualFold(string(f[2]), "octet") && len(f[len(f)-1]) == 0 && len(f)%2 == 0
}
func serve(c *net.UDPConn, ip net.IP, b []byte) error {
	var buf [2048]byte
	end := time.Now().Add(100 * time.Second)
	var peer *net.UDPAddr
	c.SetReadDeadline(time.Now().Add(35 * time.Second))
	for {
		n, addr, e := c.ReadFromUDP(buf[:])
		if e != nil {
			return e
		}
		if addr.IP.Equal(ip) && allowedRRQ(buf[:n]) {
			peer = addr
			break
		}
	}
	for off, block := 0, uint16(1); off <= len(b); off, block = off+512, block+1 {
		data := b[off:min(off+512, len(b))]
		pkt := append([]byte{0, 3, byte(block >> 8), byte(block)}, data...)
		ok := false
		for trial := 0; trial < 6 && !ok; trial++ {
			if time.Now().After(end) {
				return fmt.Errorf("传输超时")
			}
			if _, e := c.WriteToUDP(pkt, peer); e != nil {
				return e
			}
			c.SetReadDeadline(time.Now().Add(time.Second))
			for {
				n, addr, e := c.ReadFromUDP(buf[:])
				if e != nil {
					if os.IsTimeout(e) {
						break
					}
					return e
				}
				if !addr.IP.Equal(ip) || addr.Port != peer.Port {
					continue
				}
				if n == 4 && binary.BigEndian.Uint16(buf[:2]) == 4 && binary.BigEndian.Uint16(buf[2:4]) == block {
					ok = true
					break
				}
				if n >= 2 && buf[1] == 5 {
					return fmt.Errorf("原厂 TFTP 返回错误")
				}
			}
		}
		if !ok {
			return fmt.Errorf("传输块 %d 未确认，未启动镜像", block)
		}
	}
	return nil
}

const factoryPrompt = "(?m)^[ \\t]*ECNT> *$"
const factoryVer = "U-Boot 2014.04-rc1 (Mar 15 2024 - 15:13:21) AXON 1.6"

func (s *session) factoryHold() error {
	if e := s.stockPrompt(); e != nil {
		return e
	}
	return s.factoryIdentity(true)
}
func (s *session) stockPrompt() error {
	if e := s.wait("(?m)^"+regexp.QuoteMeta(factoryVer)+"\\r?\\n", 120*time.Second); e != nil {
		return fmt.Errorf("未确认原厂 AXON 1.6 启动横幅，停止")
	}
	if e := s.wait("Hit any key to stop autoboot:", 30*time.Second); e != nil {
		return e
	}
	if e := s.send("\x03"); e != nil {
		return e
	}
	if e := s.wait(factoryPrompt, short); e != nil {
		return e
	}
	return nil
}
func (s *session) factoryIdentity(network bool) error {
	lines := []string{"ver=" + factoryVer, "vendor=ecnt", "board=an7581_evb", "bootcmd=flash read 0x602100 0x0FDF00 $loadaddr; bootm", "loadaddr=0x81800000"}
	if network {
		lines = append(lines, "ipaddr="+boardIP, "serverip="+hostIP)
	}
	for _, line := range lines {
		key := strings.SplitN(line, "=", 2)[0]
		if e := s.ask("printenv "+key, "(?m)^[ \\t]*"+regexp.QuoteMeta(line)+"[ \\t]*\\r*\\n", short); e != nil {
			return fmt.Errorf("原厂参数 %s 不符或未读到，停止", key)
		}
		if e := s.wait(factoryPrompt, short); e != nil {
			return e
		}
	}
	return nil
}

// Compare only the bytes just delivered at the fixed staging address.
// Keep output in memory, discard each line immediately and never log it.
func (s *session) compareRAM(b []byte) error {
	if len(b) != slotSize || sum(b) != slotSHA {
		return fmt.Errorf("二级引导摘要错误")
	}
	fmt.Println("原厂未提供 crc32。开始逐字节核对已传入镜像，约 6 分钟，期间勿断电。")
	if e := s.send("md.b 0x81800000 0xdddb2\r"); e != nil {
		return e
	}
	until := time.Now().Add(10 * time.Minute)
	for off := 0; off < len(b); {
		if time.Now().After(until) {
			return fmt.Errorf("镜像回读超时")
		}
		i := strings.IndexByte(s.buf, '\n')
		if i < 0 {
			if len(s.buf) > 4096 || strings.Contains(s.buf, "ECNT>") {
				return fmt.Errorf("未读到完整镜像")
			}
			part, e := s.receive()
			if e != nil {
				return e
			}
			s.buf += part
			continue
		}
		line := strings.TrimSpace(s.buf[:i])
		s.buf = s.buf[i+1:]
		if line == "" || line == "md.b 0x81800000 0xdddb2" {
			continue
		}
		words := strings.Fields(line)
		n := min(16, len(b)-off)
		if len(words) < 1+n || !strings.EqualFold(words[0], fmt.Sprintf("%08x:", 0x81800000+off)) {
			return fmt.Errorf("回读地址不符，未启动")
		}
		row, e := hex.DecodeString(strings.Join(words[1:n+1], ""))
		if e != nil || !bytes.Equal(row, b[off:off+n]) {
			return fmt.Errorf("镜像回读不符，未启动")
		}
		off += n
		if off%131072 == 0 {
			fmt.Printf("已核对 %d / %d 字节\n", off, len(b))
		}
	}
	return s.wait(factoryPrompt, short)
}
func (s *session) checkRAM(b []byte) error {
	if e := s.wait(factoryPrompt, short); e != nil {
		return e
	}
	cmd := fmt.Sprintf("crc32 0x81800000 0x%x", len(b))
	if e := s.send(cmd + "\r"); e != nil {
		return e
	}
	marker := regexp.MustCompile(fmt.Sprintf("(?im)==>[ ]*%08x[ ]*\\r?\\n", crc32.ChecksumIEEE(b)))
	ready := regexp.MustCompile(factoryPrompt)
	end := time.Now().Add(short)
	for time.Now().Before(end) && len(s.buf) < 4096 {
		if ready.MatchString(s.buf) {
			answer := s.buf
			s.buf = ""
			if marker.MatchString(answer) {
				return nil
			}
			if strings.Contains(answer, "Unknown command") && strings.Contains(answer, "crc32") && !strings.Contains(answer, "==>") {
				return s.compareRAM(b)
			}
			break
		}
		part, e := s.receive()
		if e != nil {
			return e
		}
		s.buf += part
	}
	return fmt.Errorf("未确认 RAM CRC32，停止启动")
}
func (s *session) ram(b []byte) error {
	if sum(b) != slotSHA {
		return fmt.Errorf("二级引导摘要错误")
	}
	fmt.Println("电脑直连千兆 LAN，静态 192.168.1.10/24。现在给 AP 正常上电，不按 Reset。")
	if e := s.factoryHold(); e != nil {
		return e
	}
	c, e := net.ListenUDP("udp4", &net.UDPAddr{IP: net.ParseIP(hostIP), Port: 69})
	if e != nil {
		return fmt.Errorf("无法绑定有线地址 192.168.1.10 UDP 69，请核对网卡及端口占用。%w", e)
	}
	defer c.Close()
	fmt.Println("原厂版本及参数匹配，开始 TFTP。仅向隔离直连设备传输二级镜像。")
	if e = s.send("tftpboot 0x81800000 " + slotFile + "\r"); e != nil {
		return e
	}
	finished := make(chan error, 1)
	go func() { finished <- serve(c, net.ParseIP(boardIP), b) }()
	// Drain UART progress while TFTP runs so the Windows serial FIFO cannot overflow.
	if e = s.wait(fmt.Sprintf("Bytes transferred = %d([ (]|\\r|\\n)", len(b)), 105*time.Second); e != nil {
		return e
	}
	if e = <-finished; e != nil {
		return e
	}
	if e = s.checkRAM(b); e != nil {
		return e
	}
	c.Close()
	return s.launchRAM()
}
func (s *session) slotReadback() error {
	line := "test \"$(cat /tmp/sysinfo/board_name)\" = gemtek,xr1710g && test \"$(cat /sys/class/net/cpu/address)\" = " + deviceMAC + " && test \"$(cat /sys/class/mtd/mtd3/name)\" = chainloader && test \"$(cat /sys/class/mtd/mtd3/size)\" = 1048576 && test \"$(head -c 908722 /dev/mtd3ro | sha256sum | cut -d' ' -f1)\" = " + slotSHA + " && printf '\\n%s%s\\n' XR SLOTOK"
	return s.ask(line, "(?m)^XRSLOTOK\\r?$", 30*time.Second)
}
