package main

import (
	"archive/tar"
	"bytes"
	"compress/gzip"
	"crypto/rand"
	"crypto/sha256"
	"encoding/base64"
	"fmt"
	"io"
	"regexp"
	"strings"
	"time"
)

const firmware = "XR1710G-7c3da86a.itb"
const settings = "settings.tar.gz"
const imageHash = "f1dd7b6290a49e143084eb2a30d6174c80a688198c1c75660017b2d529769aa0"
const imageSize = 21582131
const version = "20261215-7c3da86a-local"

var configHash, deviceMAC, networkHash, wifiHash string

func sum(b []byte) string { return fmt.Sprintf("%x", sha256.Sum256(b)) }
func validBinding() bool {
	for _, h := range []string{configHash, networkHash, wifiHash} {
		if !regexp.MustCompile("^[0-9a-f]{64}$").MatchString(h) {
			return false
		}
	}
	return regexp.MustCompile("^([0-9a-f]{2}:){5}[0-9a-f]{2}$").MatchString(deviceMAC)
}
func inspect(b []byte) error {
	if !validBinding() || len(b) > 1048576 || sum(b) != configHash {
		return fmt.Errorf("本机配置摘要不匹配")
	}
	z, e := gzip.NewReader(bytes.NewReader(b))
	if e != nil {
		return e
	}
	defer z.Close()
	r := tar.NewReader(z)
	found := map[string]bool{}
	for {
		h, e := r.Next()
		if e == io.EOF {
			break
		}
		if e != nil {
			return e
		}
		if !strings.HasPrefix(h.Name, "etc/") || strings.Contains(h.Name, "..") || h.Typeflag != tar.TypeReg || found[h.Name] || h.Size > 1048576 {
			return fmt.Errorf("配置归档结构异常")
		}
		found[h.Name] = true
		if h.Name == "etc/config/network" || h.Name == "etc/config/wireless" {
			raw, e := io.ReadAll(r)
			if e != nil {
				return e
			}
			expected := networkHash
			if h.Name == "etc/config/wireless" {
				expected = wifiHash
			}
			if sum(raw) != expected {
				return fmt.Errorf("网络或无线配置不匹配")
			}
		}
	}
	for _, k := range []string{"etc/config/network", "etc/config/wireless", "etc/config/system", "etc/shadow"} {
		if !found[k] {
			return fmt.Errorf("配置缺项 %s", k)
		}
	}
	return nil
}
func check() ([]byte, error) {
	f, e := readAsset(firmware)
	if e != nil {
		return nil, e
	}
	if len(f) != imageSize || sum(f) != imageHash {
		return nil, fmt.Errorf("固件摘要不匹配")
	}
	b, e := readAsset(settings)
	if e != nil {
		return nil, e
	}
	return b, inspect(b)
}

type link interface {
	send(string) error
	receive() (string, error)
}
type session struct {
	link
	buf        string
	layoutOK   bool
	privateRAM bool
}

func (s *session) wait(pattern string, d time.Duration) error {
	re := regexp.MustCompile(pattern)
	deadline := time.Now().Add(d)
	for time.Now().Before(deadline) {
		if loc := re.FindStringIndex(s.buf); loc != nil {
			if strings.Contains(s.buf[:loc[1]], "XR1710G: detected UBI 2.0 on 'ubi'") {
				s.layoutOK = true
			}
			s.buf = s.buf[loc[1]:]
			return nil
		}
		data, e := s.receive()
		if e != nil {
			return e
		}
		s.buf += data
		if len(s.buf) > 32768 {
			s.buf = s.buf[len(s.buf)-16384:]
		}
	}
	return fmt.Errorf("串口等待超时，未确认成功。停止发送，请检查当前启动阶段")
}
func (s *session) ask(line, marker string, d time.Duration) error {
	s.buf = ""
	if err := s.send(line + "\r"); err != nil {
		return err
	}
	return s.wait(marker, d)
}

const banner = "(?m)^U-Boot 2026[.]07-00760-gab7fd65100f1([ (]|\\r|\\n)"
const prompt = "(?m)^U-Boot> *$"
const rootPrompt = "(?m)^root@[A-Za-z0-9_.-]+:[^\\r\\n]{0,128}# *$"
const short = 8 * time.Second

func (s *session) hold() error { return s.holdFor(120 * time.Second) }
func (s *session) holdFor(limit time.Duration) error {
	s.layoutOK = false
	if e := s.wait(banner, limit); e != nil {
		return e
	}
	if e := s.wait("Hit any key to stop autoboot:", 30*time.Second); e != nil {
		return e
	}
	if e := s.send(" "); e != nil {
		return e
	}
	if e := s.wait(prompt, short); e != nil {
		return e
	}
	if e := s.ask("printenv ethaddr eth1addr", "(?im)^eth(1)?addr="+regexp.QuoteMeta(deviceMAC)+"\\r?\\n", short); e != nil {
		return fmt.Errorf("U-Boot MAC 未匹配，已停止。未执行恢复命令")
	}
	return s.wait(prompt, short)
}
func (s *session) root() error {
	if e := s.send("\r"); e != nil {
		return e
	}
	if e := s.wait(rootPrompt, 5*time.Second); e == nil {
		return nil
	}
	fmt.Println("等待 Linux 控制台。若系统要求登录，请用终端完成登录后关闭终端再选配置恢复。")
	if e := s.wait("Please press Enter to activate this console", 120*time.Second); e != nil {
		return e
	}
	return s.ask("", rootPrompt, short)
}
func (s *session) probe(tag string) error {
	line := "test \"$(id -u)\" = 0 && test \"$(cat /tmp/sysinfo/board_name)\" = gemtek,xr1710g && test \"$(cat /sys/class/net/cpu/address)\" = " + deviceMAC + " && test \"$(cat /etc/openwrt_version)\" = " + version + " && test \"$(cat /sys/class/ubi/ubi0_0/name)\" = fit && grep -q ' /overlay ubifs rw,' /proc/mounts && test \"$(head -c 21582131 /dev/ubiblock0_0 | sha256sum | cut -d' ' -f1)\" = " + imageHash + " && printf '\\n%s%s\\n' XR " + tag
	return s.ask(line, "(?m)^XR"+tag+"\\r?$", 40*time.Second)
}
func (s *session) restore(b []byte) error {
	if e := inspect(b); e != nil {
		return e
	}
	var nonce [8]byte
	if _, e := rand.Read(nonce[:]); e != nil {
		return e
	}
	tag := fmt.Sprintf("%x", nonce)
	if e := s.probe(tag); e != nil {
		return fmt.Errorf("未确认本机身份、固件或可写层，拒绝回填。%w", e)
	}
	data := base64.StdEncoding.EncodeToString(b)
	// Each payload is input to read, never a shell command. Abort on loss of ACK.
	n := (len(data) + 127) / 128
	line := fmt.Sprintf("(umask 077; d=$(mktemp -d /tmp/xr.XXXXXX) || exit 1; trap 'rm -f \"$d/b\" \"$d/c\"; rmdir \"$d\"' EXIT; i=0; while [ $i -lt %d ]; do printf '\\n%%s:%%s\\n' %s $i; IFS= read -r -s -t 15 v || exit 1; printf '%%s' \"$v\" >>\"$d/b\" || exit 1; i=$((i+1)); done; base64 -d <\"$d/b\" >\"$d/c\" && test \"$(sha256sum \"$d/c\"|cut -d' ' -f1)\" = %s && printf '\\n%%s:ready\\n' %s && IFS= read -r -s -t 15 ok && test \"$ok\" = %s && sysupgrade -r \"$d/c\" && sync && printf '\\n%%s:done\\n' %s)", n, tag, configHash, tag, tag, tag)
	if e := s.send(line + "\r"); e != nil {
		return e
	}
	for i := 0; i < n; i++ {
		if e := s.wait(fmt.Sprintf("(?m)^%s:%d\\r?\\n", tag, i), short); e != nil {
			return e
		}
		end := min(128, len(data))
		time.Sleep(25 * time.Millisecond)
		if e := s.send(data[:end] + "\r"); e != nil {
			return e
		}
		data = data[end:]
	}
	if e := s.wait("(?m)^"+tag+":ready\\r?\\n", short); e != nil {
		return e
	}
	time.Sleep(25 * time.Millisecond)
	if e := s.send(tag + "\r"); e != nil {
		return e
	}
	if e := s.wait("(?m)^"+tag+":done\\r?\\n", 45*time.Second); e != nil {
		return fmt.Errorf("写入结果未知，勿断电，检查控制台。%w", e)
	}
	return s.verify(tag)
}
func (s *session) verify(tag string) error {
	line := "test \"$(sha256sum /etc/config/network|cut -d' ' -f1)\" = " + networkHash + " && test \"$(sha256sum /etc/config/wireless|cut -d' ' -f1)\" = " + wifiHash + " && printf '\\n%s%s\\n' OK " + tag
	return s.ask(line, "(?m)^OK"+tag+"\\r?$", short)
}
