package main

import (
	"bytes"
	"errors"
	"fmt"
	"hash/crc32"
	"io"
	"net/http"
	"os"
	"strings"
	"testing"
)

func crcReply(slot bool, b []byte, delta uint32) string {
	label := fmt.Sprintf("%d bytes read from volume fit to 0x81800000", len(b))
	if slot {
		label = "Reading 1048576 byte(s) (512 page(s)) at offset 0x00600000"
	}
	return fmt.Sprintf("%s\r\ncrc32 for 81800000 ... %08x ==> %08x\r\nU-Boot> ", label, 0x81800000+len(b)-1, crc32.ChecksumIEEE(b)^delta)
}
func TestEnsure(t *testing.T) {
	deviceMAC = "02:00:00:00:00:01"
	for _, slot := range []bool{true, false} {
		for _, scenario := range []string{"skip", "mismatch", "unknown", "unstable", "failedReadback", "lost", "refused", "layout"} {
			b := []byte("fixture")
			m := &mock{}
			writes := 0
			s := &session{link: m, layoutOK: scenario != "layout"}
			r := &recovery{s: s, slot: b, fw: b, viaRAM: scenario != "refused", confirm: func(string) string {
				if scenario == "refused" {
					return ""
				}
				return "ERASE-UBI"
			}, post: func(_ *session, target bool, data []byte, _ bool) error {
				if target != slot || !bytes.Equal(b, data) {
					t.Fatal("target")
				}
				writes++
				if scenario == "lost" {
					return io.EOF
				}
				return nil
			}}
			m.in = []string{crcReply(slot, b, 1), crcReply(slot, b, 1)}
			switch scenario {
			case "skip":
				m.in[0] = crcReply(slot, b, 0)
			case "unknown":
				m.in[0] = "Failure while reading\r\nU-Boot> "
			case "unstable":
				m.in[1] = crcReply(slot, b, 2)
			case "layout":
				if slot {
					continue
				}
			}
			vars := []string{"recovery_mtd=fit", "recovery_ubi_part=ubi", "## Error: \"recovery_dev\" not defined"}
			if slot {
				vars = []string{"recovery_dev_uboot=spi-nand0", "uboot_ofs=0x600000", "recovery_size_uboot=0x100000"}
			}
			for _, v := range vars {
				m.in = append(m.in, v+"\r\nU-Boot> ")
			}
			var mismatch uint32
			if scenario == "failedReadback" {
				mismatch = 1
			}
			m.in = append(m.in, "U-Boot 2026.07-00760-gab7fd65100f1 (test)\r\nXR1710G: detected UBI 2.0 on 'ubi'\r\nHit any key to stop autoboot: 3", "\r\nU-Boot> ", "ethaddr="+deviceMAC+"\r\nU-Boot> ", crcReply(slot, b, mismatch))
			err := r.ensure(slot)
			expected := 0
			if scenario == "mismatch" || scenario == "lost" || scenario == "failedReadback" {
				expected = 1
			}
			if writes != expected || (err == nil) != (scenario == "skip" || scenario == "mismatch") {
				t.Fatalf("slot=%v %s writes %d err %v", slot, scenario, writes, err)
			}
		}
	}
}

type transport func(*http.Request) (*http.Response, error)

func (f transport) RoundTrip(req *http.Request) (*http.Response, error) { return f(req) }
func TestPostTargets(t *testing.T) {
	dir := os.Getenv("XR_SLOT_TEST")
	if dir == "" {
		t.Skip("private assets unavailable")
	}
	for _, slot := range []bool{true, false} {
		name, path := firmware, "/upload/firmware?layout=2.0"
		if slot {
			name, path = slotFile, "/upload/uboot"
		}
		data, e := os.ReadFile(dir + "/" + name)
		if e != nil {
			t.Fatal(e)
		}
		calls := 0
		c := isolatedClient()
		c.Transport = transport(func(req *http.Request) (*http.Response, error) {
			calls++
			body, e := io.ReadAll(req.Body)
			if e != nil || req.Method != "POST" || req.URL.String() != baseURL+path || !bytes.Equal(body, data) || int(req.ContentLength) != len(data) {
				t.Fatal("invalid request")
			}
			return nil, errors.New("simulated disconnect")
		})
		if upload(c, slot, data) == nil || calls != 1 {
			t.Fatal("lost POST retried")
		}
		if upload(c, !slot, data) == nil || calls != 1 {
			t.Fatal("wrong path accepted")
		}
	}
}
func TestConfigComparison(t *testing.T) {
	for _, v := range []string{"XRSAME", "XRDIFF", ""} {
		m := &mock{in: []string{"\r\n" + v + "\r\n"}}
		s := &session{link: m}
		ok, e := s.matchesConfig(sample())
		if ok != (v == "XRSAME") || (e != nil) != (v == "") {
			t.Fatal(v)
		}
		if !strings.Contains(m.out[0], "/etc/config/wireless") {
			t.Fatal("missing config")
		}
	}
}
func TestPrivateFlow(t *testing.T) {
	dir := os.Getenv("XR_BUNDLE")
	if dir == "" {
		t.Skip("private assets unavailable")
	}
	image, _ := os.ReadFile(dir + "/" + firmware)
	slot, _ := os.ReadFile(dir + "/" + slotFile)
	b, _ := os.ReadFile(dir + "/" + settings)
	for _, full := range []bool{true, false} {
		m := &mock{in: []string{crcReply(true, slot, 0), crcReply(false, image, 0), "Please press Enter to activate this console", "\r\nroot@xr:~# ", "\r\nXRHOSTOK\r\n", "\r\nXRSLOTOK\r\n"}}
		for i := 0; i < 12; i++ {
			m.in = append(m.in, "\r\nXRSAME\r\n")
		}
		r := &recovery{s: &session{link: m}, slot: slot, fw: image, config: b}
		if err := r.run(full); err != nil {
			t.Fatal(err)
		}
		if !full && len(m.out) != 2 {
			t.Fatal("bootloader-only mode crossed scope")
		}
	}
}
func Test10GFallbackBeforeUpload(t *testing.T) {
	line := "HTTP recovery server listening on http://192.168.255.1/\r\n"
	m := &mock{in: []string{line, "Abort by user\r\nU-Boot> ", "\r\nU-Boot> ", "recovery_port=10g\r\nU-Boot> ", line}}
	s := &session{link: m}
	c := isolatedClient()
	attempts := 0
	c.Transport = transport(func(req *http.Request) (*http.Response, error) {
		if req.Method != "GET" {
			t.Fatal("unexpected upload")
		}
		attempts++
		if attempts <= 7 {
			return nil, errors.New("no response")
		}
		return &http.Response{StatusCode: 200, Body: io.NopCloser(strings.NewReader("<title>XR1710G Recovery Mode</title>"))}, nil
	})
	if e := startWeb(s, c, false); e != nil {
		t.Fatal(e)
	}
	if strings.Join(m.out, "") != "http_recovery\r\x03setenv recovery_port 10g\rprintenv recovery_port\rhttp_recovery\r" {
		t.Fatal("unexpected serial sequence")
	}
}
