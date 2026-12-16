package main

import (
	"bytes"
	"fmt"
	"io"
	"os"
	"strings"
	"testing"
)

func TestRescueIdentity(t *testing.T) {
	old := deviceMAC
	defer func() { deviceMAC = old }()
	deviceMAC = "02:00:00:00:00:01"
	for _, ok := range []bool{true, false} {
		guard := "failed"
		if ok {
			guard = "XR3 IDENTITY OK UBI2"
		}
		m := &mock{in: []string{"U-Boot 2026.07-xr-rescue-rc3 (lab)\r\nU-Boot> ", "ethaddr=" + deviceMAC + "\r\nU-Boot> ", guard + "\r\nU-Boot> "}}
		s := session{link: m}
		if (s.launchRescue() == nil) != ok || s.privateRAM != ok || strings.Join(m.out, "") != "bootm 0x81800000\rprintenv ethaddr\rxrguard\r" {
			t.Fatal(ok)
		}
	}
}

func TestPrivateRC3(t *testing.T) {
	dir := os.Getenv("XR_BUNDLE")
	if dir == "" {
		t.Skip("private assets required")
	}
	get := func(n string) []byte {
		b, e := os.ReadFile(dir + "/" + n)
		if e != nil {
			t.Fatal(e)
		}
		return b
	}
	slot, fw, config, ram := get(slotFile), get(firmware), get(settings), get(rescueFile)
	if !validRescue(ram) || validRescue(slot) || validRescue(ram[:len(ram)-1]) {
		t.Fatal("RAM binding")
	}
	for _, tc := range []struct {
		name, posts string
		ok          bool
	}{
		{"check", "", true}, {"repair", "B", true}, {"declined", "", false}, {"wrong", "", false},
		{"guard", "", false}, {"uncertain", "B", false}, {"badread", "B", false},
		{"unstable", "", false}, {"missinglayout", "BF", false}, {"badfit", "BF", false},
		{"rebuild", "BF", true}, {"skipboot", "F", true},
	} {
		t.Run(tc.name, func(t *testing.T) {
			m := &mock{}
			s := &session{link: m, privateRAM: tc.name != "wrong"}
			feed := func(v ...string) { m.in = append(m.in, v...) }
			reply := func(v ...string) {
				for _, w := range v {
					feed(w + "\r\nU-Boot> ")
				}
			}
			arm := func(name string) {
				g := "XR3 IDENTITY OK UBI2"
				if tc.name == "guard" {
					g = "failed"
				}
				reply(g, "", "xr_arm="+name)
			}
			if tc.name == "skipboot" {
				feed(crcReply(true, slot, 0))
			} else {
				delta := uint32(1)
				if tc.name == "unstable" {
					delta = 2
				}
				feed(crcReply(true, slot, 1), crcReply(true, slot, delta))
			}
			reply("recovery_dev_uboot=spi-nand0", "uboot_ofs=0x600000", "recovery_size_uboot=0x100000")
			mode := "REBUILD"
			if tc.name == "check" {
				mode = "CHECK"
			} else if tc.name == "repair" {
				mode = "REPAIR"
			} else {
				reply("recovery_mtd=fit", "recovery_ubi_part=ubi", "## Error: \"recovery_dev\" not defined")
			}
			if tc.name != "skipboot" {
				arm("slot")
				delta := uint32(0)
				if tc.name == "badread" {
					delta = 1
				}
				feed(crcReply(true, slot, delta))
			}
			arm("system")
			layout := "XR1710G: detected UBI 2.0 on 'ubi'"
			if tc.name == "missinglayout" {
				layout = ""
			}
			delta := uint32(0)
			if tc.name == "badfit" {
				delta = 1
			}
			feed("U-Boot 2026.07-00760-gab7fd65100f1 (test)\r\n"+layout+"\r\nHit any key to stop autoboot: 3", "\r\nU-Boot> ", "ethaddr="+deviceMAC+"\r\nU-Boot> ", crcReply(true, slot, 0), crcReply(false, fw, delta), "Please press Enter to activate this console", "\r\nroot@xr:~# ", "\r\nXRHOSTOK\r\n", "\r\nXRSLOTOK\r\n")
			for i := 0; i < 12; i++ {
				feed("\r\nXRSAME\r\n")
			}
			posts := ""
			r := recovery{s: s, fw: fw, slot: slot, config: config, viaRAM: true, confirm: func(string) string {
				if tc.name == "declined" {
					return ""
				}
				return "ERASE-UBI"
			},
				post: func(_ *session, boot bool, data []byte, via bool) error {
					if !via || strings.Contains(strings.Join(m.out, ""), "ubi read") {
						t.Fatal("old fit dependency")
					}
					if boot {
						posts += "B"
						if !bytes.Equal(data, slot) {
							t.Fatal("slot")
						}
					} else {
						posts += "F"
						if !bytes.Equal(data, fw) {
							t.Fatal("fit")
						}
					}
					if tc.name == "uncertain" {
						return io.EOF
					}
					return nil
				}}
			err := r.recoverPrivate(mode)
			if (err == nil) != tc.ok || posts != tc.posts {
				t.Fatalf("posts %s err %v", posts, err)
			}
			out := strings.Join(m.out, "")
			if strings.Contains(out, "saveenv") || (posts == "" && strings.Contains(out, "setenv")) {
				t.Fatal("unexpected mutation")
			}
		})
	}
	m := &mock{}
	for _, v := range []string{"ver=" + factoryVer, "vendor=ecnt", "board=an7581_evb", "bootcmd=flash read 0x602100 0x0FDF00 $loadaddr; bootm", "loadaddr=0x81800000"} {
		m.in = append(m.in, v+"\r\nECNT> ")
	}
	m.in = append(m.in, "loady - load binary file over serial line (ymodem mode)\r\nECNT> ", "## Ready for binary (ymodem) download to 0x81800000 at 115200 bps...\r\nC", "\x06C")
	for n := 0; n < len(ram); n += 1024 {
		m.in = append(m.in, "\x06")
	}
	m.in = append(m.in, "\x06C", fmt.Sprintf("\x06\r\n## Total Size = 0x%x = %d Bytes\r\nECNT> ", len(ram), len(ram)), strings.Replace(crcReply(false, ram, 0), "U-Boot>", "ECNT>", 1), "U-Boot 2026.07-xr-rescue-rc3 (test)\r\nU-Boot> ", "ethaddr="+deviceMAC+"\r\nU-Boot> ", "XR3 IDENTITY OK UBI2\r\nU-Boot> ")
	s := session{link: m}
	if err := s.serialBoot(ram, true, false); err != nil || !s.privateRAM {
		t.Fatalf("transfer %v", err)
	}
}
