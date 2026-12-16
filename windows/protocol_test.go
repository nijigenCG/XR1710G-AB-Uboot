package main

import (
	"archive/tar"
	"bytes"
	"compress/gzip"
	"fmt"
	"io"
	"os"
	"os/exec"
	"path/filepath"
	"strings"
	"testing"
	"time"
)

type mock struct{ in, out []string }

func (m *mock) receive() (string, error) {
	if len(m.in) == 0 {
		return "", io.EOF
	}
	r := m.in[0]
	m.in = m.in[1:]
	return r, nil
}
func (m *mock) send(d string) error { m.out = append(m.out, d); return nil }
func TestHandshake(t *testing.T) {
	deviceMAC = "02:00:00:00:00:01"
	for _, v := range []struct {
		name, version, mac string
		ok                 bool
	}{
		{"correct", "2026.07-00760-gab7fd65100f1", deviceMAC, true},
		{"wrong version", "2026.07-00760-gab7fd65100f2", deviceMAC, false},
		{"factory", "2014.04-rc1", deviceMAC, false},
		{"wrong board", "2026.07-00760-gab7fd65100f1", "02:00:00:00:00:02", false},
	} {
		t.Run(v.name, func(t *testing.T) {
			m := &mock{in: []string{"U-Bo", "ot " + v.version + " (lab)\r\nHit any key to stop autoboot:  2", "\r\nU-Boot> ", "ethaddr=" + v.mac + "\r\nU-Boot> "}}
			s := session{link: m}
			if (s.hold() == nil) != v.ok {
				t.Fatal("wrong decision")
			}
			if !v.ok && v.mac == deviceMAC && len(m.out) != 0 {
				t.Fatal("unexpected TX")
			}
			if len(m.out) > 2 {
				t.Fatal("extra command")
			}
		})
	}
}
func sample() []byte {
	deviceMAC = "02:00:00:00:00:01"
	networkHash = sum([]byte("net"))
	wifiHash = sum([]byte("wifi"))
	var b bytes.Buffer
	z := gzip.NewWriter(&b)
	r := tar.NewWriter(z)
	for _, pair := range [][2]string{{"network", "net"}, {"wireless", "wifi"}, {"system", "sys"}, {"../shadow", "fake"}} {
		name := "etc/config/" + pair[0]
		if pair[0] == "../shadow" {
			name = "etc/shadow"
		}
		r.WriteHeader(&tar.Header{Name: name, Mode: 0600, Size: int64(len(pair[1]))})
		r.Write([]byte(pair[1]))
	}
	r.Close()
	z.Close()
	configHash = sum(b.Bytes())
	return b.Bytes()
}
func TestRefuse(t *testing.T) {
	b := sample()
	m := &mock{}
	s := session{link: m}
	if s.restore(b) == nil || len(m.out) != 1 || !strings.Contains(m.out[0], imageHash) {
		t.Fatal("unverified host")
	}
	b[0] ^= 1
	if s.restore(b) == nil || len(m.out) != 1 {
		t.Fatal("corrupt backup sent")
	}
}

type sandbox struct {
	dir   string
	in    io.WriteCloser
	out   io.ReadCloser
	cmd   *exec.Cmd
	reply string
	flip  bool
}

func (x *sandbox) send(d string) error {
	if strings.HasPrefix(d, "test ") {
		p := strings.Fields(d)
		label := "XR"
		if strings.Contains(d, "/etc/config/network") {
			label = "OK"
		}
		x.reply = label + p[len(p)-1] + "\r\n"
		return nil
	}
	if strings.HasPrefix(d, "(umask") {
		if strings.Count(d, "sysupgrade -r") != 1 {
			return fmt.Errorf("no restore command")
		}
		d = strings.Replace(d, "sysupgrade -r", "cp", 1)
		d = strings.Replace(d, "&& sync &&", "result &&", 1)
		d = strings.Replace(d, "/tmp/xr.", "./xr.", 1)
		shell := "/usr/bin/busybox"
		if p := os.Getenv("XR_BUSYBOX"); p != "" {
			shell = p
		}
		x.cmd = exec.Command(shell, "ash", "-c", d[:len(d)-1])
		if loader := os.Getenv("XR_LOADER"); loader != "" {
			x.cmd = exec.Command(loader, "--library-path", filepath.Dir(loader), shell, "ash", "-c", d[:len(d)-1])
		}
		x.cmd.Dir = x.dir
		x.cmd.Stderr = os.Stderr
		var err error
		if x.in, err = x.cmd.StdinPipe(); err != nil {
			return err
		}
		if x.out, err = x.cmd.StdoutPipe(); err != nil {
			return err
		}
		return x.cmd.Start()
	}
	if x.flip {
		d = "A" + d[1:]
		x.flip = false
	}
	_, e := io.WriteString(x.in, strings.TrimSuffix(d, "\r")+"\n")
	return e
}
func (x *sandbox) receive() (string, error) {
	if x.reply != "" {
		v := x.reply
		x.reply = ""
		return v, nil
	}
	var b [32]byte
	n, e := x.out.Read(b[:])
	return string(b[:n]), e
}
func TestTransfer(t *testing.T) {
	for _, bad := range []bool{false, true} {
		x := &sandbox{dir: t.TempDir(), flip: bad}
		s := session{link: x}
		b := sample()
		e := s.restore(b)
		if x.cmd == nil {
			t.Fatal(e)
		}
		x.in.Close()
		x.cmd.Wait()
		file, err := os.ReadFile(filepath.Join(x.dir, "result"))
		if bad {
			if e == nil || err == nil {
				t.Fatal("accepted damaged serial frame")
			}
		} else if e != nil || !bytes.Equal(b, file) {
			t.Fatalf("failed %v / %v", e, err)
		}
	}
}
func TestSplit(t *testing.T) {
	m := &mock{in: []string{"\r\nroot@xr", "1710g:~# "}}
	s := session{link: m}
	if e := s.wait(rootPrompt, time.Second); e != nil {
		t.Fatal(e)
	}
}
func TestBundle(t *testing.T) {
	dir := os.Getenv("XR_BUNDLE")
	if dir == "" {
		t.Skip("no private bundle")
	}
	old, _ := os.Getwd()
	defer os.Chdir(old)
	if e := os.Chdir(dir); e != nil {
		t.Fatal(e)
	}
	b, err := check()
	if err != nil {
		t.Fatal(err)
	}
	x := &sandbox{dir: t.TempDir()}
	s := session{link: x}
	if e := s.restore(b); e != nil {
		t.Fatal(e)
	}
	x.in.Close()
	if e := x.cmd.Wait(); e != nil {
		t.Fatal(e)
	}
	result, e := os.ReadFile(filepath.Join(x.dir, "result"))
	if e != nil || !bytes.Equal(b, result) {
		t.Fatal("backup transport mismatch")
	}
	t.Logf("simulated transfer verified, %d bytes", len(b))
}
