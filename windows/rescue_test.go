package main

import (
	"bytes"
	"encoding/binary"
	"fmt"
	"hash/crc32"
	"net"
	"os"
	"strings"
	"testing"
	"time"
)

func TestFactory(t *testing.T) {
	for _, bad := range []string{"", "board", "vendor", "bootcmd", "ver", "serverip", "ipaddr", "loadaddr", "unknown"} {
		m := &mock{in: []string{"\r\n" + factoryVer + "\r\nHit any key to stop autoboot:  4", "\r\nECNT> "}}
		if bad == "unknown" {
			m.in[0] = "U-Boot 2014.04 unknown\r\nHit any key to stop autoboot:  4"
		}
		for _, line := range []string{"ver=" + factoryVer, "vendor=ecnt", "board=an7581_evb", "bootcmd=flash read 0x602100 0x0FDF00 $loadaddr; bootm", "loadaddr=0x81800000", "ipaddr=192.168.1.1", "serverip=192.168.1.10"} {
			if strings.HasPrefix(line, bad+"=") {
				line += "bad"
			}
			m.in = append(m.in, "\r\n"+line+"\r\nECNT> ")
		}
		s := session{link: m}
		if (s.factoryHold() == nil) != (bad == "") {
			t.Fatalf("unexpected decision %q", bad)
		}
		if bad == "unknown" && len(m.out) > 0 {
			t.Fatal("unknown board received TX")
		}
		for _, cmd := range m.out {
			if cmd != "\x03" && !strings.HasPrefix(cmd, "printenv ") {
				t.Fatal("unexpected command")
			}
		}
	}
}
func TestCrc(t *testing.T) {
	b := []byte("abc")
	for _, bad := range []bool{false, true} {
		val := crc32.ChecksumIEEE(b)
		if bad {
			val++
		}
		m := &mock{in: []string{"\r\nECNT> ", fmt.Sprintf("\r\nCRC32 for 81800000 ... 81800002 ==> %08x\r\nECNT> ", val)}}
		s := session{link: m}
		if (s.checkRAM(b) == nil) == bad {
			t.Fatal("invalid CRC decision")
		}
	}
}
func TestRequests(t *testing.T) {
	for _, p := range []string{"", "\x00\x02" + slotFile + "\x00octet\x00", "\x00\x01settings.tar.gz\x00octet\x00", "\x00\x01../" + slotFile + "\x00octet\x00", "\x00\x01" + slotFile + "\x00netascii\x00"} {
		if allowedRRQ([]byte(p)) {
			t.Fatal("invalid RRQ accepted")
		}
	}
}
func TestLoopback(t *testing.T) {
	b := bytes.Repeat([]byte("a"), 1024)
	if dir := os.Getenv("XR_SLOT_TEST"); dir != "" {
		old, _ := os.Getwd()
		defer os.Chdir(old)
		if e := os.Chdir(dir); e != nil {
			t.Fatal(e)
		}
		var e error
		b, e = slotImage()
		if e != nil {
			t.Fatal(e)
		}
	}
	ip := net.IPv4(127, 0, 0, 1)
	server, e := net.ListenUDP("udp4", &net.UDPAddr{IP: ip})
	if e != nil {
		t.Fatal(e)
	}
	defer server.Close()
	client, e := net.DialUDP("udp4", nil, server.LocalAddr().(*net.UDPAddr))
	if e != nil {
		t.Fatal(e)
	}
	defer client.Close()
	done := make(chan error, 1)
	go func() { done <- serve(server, ip, b) }()
	client.SetDeadline(time.Now().Add(10 * time.Second))
	client.Write([]byte("\x00\x01" + slotFile + "\x00octet\x00blksize\x001468\x00tsize\x000\x00"))
	var buf [516]byte
	var got []byte
	drop := true
	for block := 1; ; {
		n, e := client.Read(buf[:])
		if e != nil {
			t.Fatal(e)
		}
		if n < 4 || buf[1] != 3 || int(binary.BigEndian.Uint16(buf[2:4])) != block {
			t.Fatal("invalid packet")
		}
		if drop {
			drop = false
			continue
		}
		got = append(got, buf[4:n]...)
		client.Write([]byte{0, 4, buf[2], buf[3]})
		if n < 516 {
			break
		}
		block++
	}
	if e := <-done; e != nil {
		t.Fatal(e)
	}
	if !bytes.Equal(got, b) {
		t.Fatal("transfer mismatch")
	}
	t.Logf("verified %d bytes after lost ACK", len(b))
}
func TestSecondary(t *testing.T) {
	deviceMAC = "02:00:00:00:00:05"
	m := &mock{in: []string{"U-Boot 2026.07-00760-gab7fd65100f1 (lab)\r\nHit any key to stop autoboot:  3", "\r\nU-Boot> ", "eth1addr=" + deviceMAC + "\r\nU-Boot> "}}
	s := session{link: m}
	if e := s.hold(); e != nil {
		t.Fatal(e)
	}
}

func TestReadbackFallback(t *testing.T) {
	dir := os.Getenv("XR_SLOT_TEST")
	if dir == "" {
		t.Skip("need private image")
	}
	old, _ := os.Getwd()
	defer os.Chdir(old)
	if e := os.Chdir(dir); e != nil {
		t.Fatal(e)
	}
	b, e := slotImage()
	if e != nil {
		t.Fatal(e)
	}
	for _, damaged := range []bool{true, false} {
		m := &mock{in: []string{"\r\nECNT> ", "Unknown command 'crc32'\r\nECNT> "}}
		var buffer strings.Builder
		for i := 0; i < len(b); i += 16 {
			data := append([]byte(nil), b[i:min(len(b), i+16)]...)
			if damaged && i == 16 {
				data[0] ^= 1
			}
			fmt.Fprintf(&buffer, "%08x: % x  ........\r\n", 0x81800000+i, data)
			if buffer.Len() > 870 {
				m.in = append(m.in, buffer.String())
				buffer.Reset()
			}
		}
		m.in = append(m.in, buffer.String()+"ECNT> ")
		s := session{link: m}
		if (s.checkRAM(b) == nil) == damaged {
			t.Fatal("wrong readback decision")
		}
	}
}
