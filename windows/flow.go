package main

import (
	"archive/tar"
	"bytes"
	"compress/gzip"
	"fmt"
	"hash/crc32"
	"io"
	"regexp"
	"strconv"
	"strings"
	"time"
)

type recovery struct {
	s                *session
	slot, fw, config []byte
	viaRAM           bool
	confirm          func(string) string
	post             func(*session, bool, []byte, bool) error
}

// Read a complete reply, not the echo of a command or a stale prompt.
func (s *session) reply(cmd string) (string, error) {
	s.buf = ""
	if e := s.send(cmd + "\r"); e != nil {
		return "", e
	}
	re := regexp.MustCompile(prompt)
	deadline := time.Now().Add(45 * time.Second)
	for time.Now().Before(deadline) && len(s.buf) < 65536 {
		if i := re.FindStringIndex(s.buf); i != nil {
			out := strings.ReplaceAll(s.buf[:i[0]], "\r", "")
			s.buf = ""
			return out, nil
		}
		part, e := s.receive()
		if e != nil {
			return "", e
		}
		s.buf += part
	}
	return "", fmt.Errorf("未得到完整的 U-Boot 响应")
}
func (s *session) env(lines ...string) error {
	for _, line := range lines {
		k := strings.SplitN(line, "=", 2)[0]
		out, e := s.reply("printenv " + k)
		if e != nil || !strings.Contains("\n"+out+"\n", "\n"+line+"\n") {
			return fmt.Errorf("环境 %s 未匹配，拒绝写入", k)
		}
	}
	return nil
}
func (s *session) readCRC(slot bool, n int) (uint32, error) {
	cmd := "mtd read spi-nand0 0x81800000 0x600000 0x100000"
	expect := "Reading 1048576 byte(s)"
	if !slot {
		cmd = fmt.Sprintf("ubi part ubi && ubi read 0x81800000 fit 0x%x", n)
		expect = fmt.Sprintf("%d bytes read from volume fit to 0x81800000", n)
	}
	out, e := s.reply(cmd + fmt.Sprintf(" && crc32 0x81800000 0x%x", n))
	if e != nil {
		return 0, e
	}
	re := regexp.MustCompile(fmt.Sprintf("(?im)^CRC32 for 81800000 [.][.][.] %08x ==> ([a-f0-9]{8})[ ]*$", 0x81800000+n-1))
	a := re.FindAllStringSubmatch(out, -1)
	if len(a) != 1 || !strings.Contains(out, expect) || strings.Contains(out, "Skipping bad block") || strings.Contains(out, "corrupted") {
		return 0, fmt.Errorf("未确认完整读取或 CRC32，未知状态不会触发刷写")
	}
	v, e := strconv.ParseUint(a[0][1], 16, 32)
	return uint32(v), e
}
func (r *recovery) ensure(slot bool) error {
	b, name := r.fw, "系统固件"
	if slot {
		b, name = r.slot, "二级 U-Boot"
	}
	want := crc32.ChecksumIEEE(b)
	fmt.Println("核对", name)
	v, e := r.s.readCRC(slot, len(b))
	if e != nil {
		return e
	}
	if v == want {
		fmt.Println(name, "与快照 CRC32 一致，跳过写入")
		return nil
	}
	v2, e := r.s.readCRC(slot, len(b))
	if e != nil || v2 != v {
		return fmt.Errorf("%s 两次读取结果不一致或失败，停止", name)
	}
	if slot {
		if !r.viaRAM {
			return fmt.Errorf("正在运行的二级可以启动但闪存摘要有差异。保留现状，先核实版本")
		}
		if e = r.s.env("recovery_dev_uboot=spi-nand0", "uboot_ofs=0x600000", "recovery_size_uboot=0x100000"); e != nil {
			return e
		}
	} else {
		if !r.s.layoutOK {
			return fmt.Errorf("未确认 UBI 2.0 实际布局，停止")
		}
		if e = r.s.env("recovery_mtd=fit", "recovery_ubi_part=ubi"); e != nil {
			return e
		}
		out, e := r.s.reply("printenv recovery_dev")
		if e != nil || !strings.Contains(out, "\"recovery_dev\" not defined") {
			return fmt.Errorf("未排除系统固件目标被重定向，停止")
		}
		if r.confirm("固件与备份不同。将重建整个 UBI 2.0，原配置、环境及其它卷会丢失。输入 ERASE-UBI 才继续 > ") != "ERASE-UBI" {
			return fmt.Errorf("已取消重建，未上传固件")
		}
	}
	if e = r.post(r.s, slot, b, r.viaRAM); e != nil {
		return e
	}
	if e = r.s.hold(); e != nil {
		return fmt.Errorf("已报告写入完成，但未确认重启后的二级引导。%w", e)
	}
	v, e = r.s.readCRC(slot, len(b))
	if e != nil || v != want {
		return fmt.Errorf("%s 重启后校验未通过，不自动重刷", name)
	}
	fmt.Println(name, "重启后校验通过")
	return nil
}
func (r *recovery) run(full bool) error {
	if sum(r.slot) != slotSHA {
		return fmt.Errorf("引导镜像不匹配")
	}
	if full {
		if sum(r.fw) != imageHash {
			return fmt.Errorf("系统镜像不匹配")
		}
		if e := inspect(r.config); e != nil {
			return e
		}
	}
	if e := r.ensure(true); e != nil {
		return e
	}
	if !full {
		fmt.Println("仅引导流程完成，将启动原系统。未请求系统刷写或配置回填。")
		return r.s.send("run boot_ubi\r")
	}
	if e := r.ensure(false); e != nil {
		return e
	}
	return r.finishLinux()
}
func (r *recovery) finishLinux() error {
	if e := r.s.send("bootm 0x81800000#config-1\r"); e != nil {
		return e
	}
	if e := r.linux(); e != nil {
		return e
	}
	same, e := r.s.matchesConfig(r.config)
	if e != nil {
		return e
	}
	if same {
		fmt.Println("备份内持久配置内容一致，跳过回填")
		return nil
	}
	fmt.Println("正在回填本机配置")
	if e = r.s.restore(r.config); e != nil {
		return e
	}
	same, e = r.s.matchesConfig(r.config)
	if e != nil || !same {
		return fmt.Errorf("回填后的文件校验未通过，未重启")
	}
	if e = r.s.send("reboot\r"); e != nil {
		return e
	}
	if e = r.linux(); e != nil {
		return e
	}
	same, e = r.s.matchesConfig(r.config)
	if e != nil || !same {
		return fmt.Errorf("重启后持久配置发生变化，请现场检查，不重复回填")
	}
	fmt.Println("系统和持久配置校验通过，请实测网络。")
	return nil
}
func (r *recovery) linux() error {
	fmt.Println("等待 Linux 控制台，最长 3 分钟")
	if e := r.s.wait("Please press Enter to activate this console|"+rootPrompt, 180*time.Second); e != nil {
		return e
	}
	if e := r.s.ask("", rootPrompt, 30*time.Second); e != nil {
		return e
	}
	if e := r.s.probe("HOSTOK"); e != nil {
		return e
	}
	return r.s.slotReadback()
}

// Compare content of persistent archive members only. First-boot scripts
// disappear after execution. Do not log file contents or accept shell syntax.
func (s *session) matchesConfig(b []byte) (bool, error) {
	z, e := gzip.NewReader(bytes.NewReader(b))
	if e != nil {
		return false, e
	}
	defer z.Close()
	tr := tar.NewReader(z)
	names, want := "", ""
	count := 0
	safe := regexp.MustCompile("^etc/[A-Za-z0-9_./+-]+$")
	flush := func() (bool, error) {
		line := "v=$(sha256sum" + names + " 2>/dev/null | sha256sum | cut -d' ' -f1); if [ \"$v\" = " + sum([]byte(want)) + " ]; then echo XR''SAME; else echo XR''DIFF; fi"
		s.buf = ""
		if e := s.send(line + "\r"); e != nil {
			return false, e
		}
		limit := time.Now().Add(15 * time.Second)
		for time.Now().Before(limit) && len(s.buf) < 16384 {
			part, e := s.receive()
			if e != nil {
				return false, e
			}
			s.buf += part
			out := strings.ReplaceAll(s.buf, "\r", "")
			if strings.Contains(out, "\nXRSAME\n") {
				return true, nil
			}
			if strings.Contains(out, "\nXRDIFF\n") {
				return false, nil
			}
		}
		return false, fmt.Errorf("配置读取未确认")
	}
	for {
		h, e := tr.Next()
		if e == io.EOF {
			break
		}
		if e != nil {
			return false, e
		}
		if strings.HasPrefix(h.Name, "etc/uci-defaults/") {
			continue
		}
		if !safe.MatchString(h.Name) || strings.Contains(h.Name, "..") || len(h.Name) > 180 {
			return false, fmt.Errorf("路径不支持")
		}
		raw, e := io.ReadAll(tr)
		if e != nil {
			return false, e
		}
		names += " /" + h.Name
		want += sum(raw) + "  /" + h.Name + "\n"
		count++
		if len(names) > 300 {
			ok, e := flush()
			if e != nil || !ok {
				return ok, e
			}
			names, want = "", ""
		}
	}
	if names != "" {
		return flush()
	}
	return count > 0, nil
}
