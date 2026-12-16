package main

import (
	"bytes"
	"encoding/binary"
	"fmt"
	"hash/crc32"
	"os"
	"strings"
	"testing"
)

func TestCRCAndControls(t *testing.T) {
	if crc16X([]byte("123456789")) != 0x31c3 {
		t.Fatal("invalid CRC16")
	}
	for _, ctl := range []string{"\x18", "ECNT> ", strings.Repeat("\x15", 6)} {
		m := &mock{in: []string{ctl}}
		s := session{link: m}
		if s.packet("test", true) == nil {
			t.Fatal("should reject")
		}
	}
}
func TestSerialSlot(t *testing.T) {
	dir := os.Getenv("XR_SLOT_TEST")
	if dir == "" {
		t.Skip("requires original slot")
	}
	b, e := os.ReadFile(dir + "/" + slotFile)
	if e != nil {
		t.Fatal(e)
	}
	testTransfer(t, b, false)
}
func testTransfer(t *testing.T, b []byte, lab bool) {
	cases := []string{"TEST", "badCRC", "wrongBoard", "cancel"}
	if !lab {
		cases = append(cases, "ECNT")
	}
	for _, test := range cases {
		m := &mock{}
		for _, line := range []string{"ver=" + factoryVer, "vendor=ecnt", "board=an7581_evb", "bootcmd=flash read 0x602100 0x0FDF00 $loadaddr; bootm", "loadaddr=0x81800000"} {
			if test == "wrongBoard" && strings.HasPrefix(line, "board=") {
				line = "board=other"
			}
			m.in = append(m.in, "\r\n    "+line+"\r\n    ECNT> ")
		}
		m.in = append(m.in, "loady - load binary file over serial line (ymodem mode)\r\nECNT> ", "## Ready for binary (ymodem) download to 0x81800000 at 115200 bps...\r\nC")
		if test == "cancel" {
			m.in = append(m.in, "\x18")
		}
		m.in = append(m.in, "\x06C")
		for i := 0; i < len(b); i += 1024 {
			if i == 1024 {
				m.in = append(m.in, "\x15")
			}
			m.in = append(m.in, "\x06")
		}
		crc := fmt.Sprintf("%08x", crc32.ChecksumIEEE(b))
		if test == "badCRC" {
			crc = "00000000"
		}
		m.in = append(m.in, "\x15\x06C", fmt.Sprintf("\x06\r\n## Total Size = 0x%08x = %d Bytes\r\nECNT> ", len(b), len(b)), fmt.Sprintf("CRC32 for 81800000 ... %08x ==> %s\r\nECNT> ", 0x81800000+len(b)-1, crc))
		deviceMAC = "02:00:00:00:00:01"
		m.in = append(m.in, "U-Boot 2026.07-00760-gab7fd65100f1 (lab)\r\nHit any key to stop autoboot: 2", "\r\nU-Boot> ", "ethaddr="+deviceMAC+"\r\nU-Boot> ")
		s := session{link: m}
		var e error
		if lab {
			e = s.netLab(b)
		} else {
			e = s.serialBoot(b, true, test == "TEST")
		}
		if (e == nil) != (test == "TEST" || test == "ECNT") {
			t.Fatalf("%s: %v", test, e)
		}
		boot := false
		var received []byte
		for _, v := range m.out {
			if strings.HasPrefix(v, "bootm ") {
				boot = true
			}
			if strings.HasPrefix(v, "flash ") || strings.HasPrefix(v, "saveenv") || strings.HasPrefix(v, "tftpboot") {
				t.Fatal("unexpected command")
			}
			if len(v) == 1029 && v[0] == 2 {
				if len(received) == 2048 && v[1] == 2 {
					continue
				}
				if v[1] != byte(len(received)/1024+1) || v[2] != ^v[1] || binary.BigEndian.Uint16([]byte(v[1027:])) != crc16X([]byte(v[3:1027])) {
					t.Fatal("bad frame")
				}
				received = append(received, v[3:1027]...)
			}
		}
		if boot != (test == "ECNT") {
			t.Fatal("boot gate", test)
		}
		if test == "wrongBoard" || test == "cancel" {
			if len(received) != 0 {
				t.Fatal("sent payload")
			}
		} else if !bytes.Equal(received[:len(b)], b) {
			t.Fatal("data mismatch")
		}
	}
}

func TestNetLab(t *testing.T) {
	s := session{}
	if s.netLab(make([]byte, 889778)) == nil {
		t.Fatal("accepted unknown FIT")
	}
	path := os.Getenv("XR_NETLAB_TEST")
	if path == "" {
		t.Skip("requires lab FIT")
	}
	b, e := os.ReadFile(path)
	if e != nil {
		t.Fatal(e)
	}
	testTransfer(t, b, true)
}
