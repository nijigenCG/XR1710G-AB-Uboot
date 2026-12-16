package main

import (
	"fmt"
	"hash/crc32"
	"regexp"
	"strings"
	"time"
)

const rescueFile = "xr-rescue-rc3.fit"

var rescueSHA string

func validRescue(data []byte) bool {
	return len(data) > 800000 && len(data) <= 1040128 && sum(data) == rescueSHA
}

// The dedicated RAM build ignores NAND environment and has no autoboot.
// It hashes DSD and checks physical geometry before accepting either target.
func (s *session) launchRescue() error {
	s.privateRAM = false
	if err := s.send("bootm 0x81800000\r"); err != nil {
		return err
	}
	if err := s.wait("(?m)^U-Boot 2026[.]07-xr-rescue-rc3 [(]", 90*time.Second); err != nil {
		return err
	}
	if err := s.wait(prompt, 60*time.Second); err != nil {
		return err
	}
	if err := s.env("ethaddr=" + deviceMAC); err != nil {
		return err
	}
	if err := s.guard(); err != nil {
		return err
	}
	s.privateRAM = true
	return nil
}
func (s *session) guard() error {
	out, err := s.reply("xrguard")
	if err != nil || !regexp.MustCompile("(?m)^XR3 IDENTITY OK UBI2$").MatchString(out) {
		return fmt.Errorf("未确认本机 DSD、NAND 与 UBI 2.0 分区边界，停止")
	}
	return nil
}
func (r *recovery) privatePost(slot bool, data []byte) error {
	if !r.s.privateRAM || !r.viaRAM {
		return fmt.Errorf("专用环境未就绪")
	}
	if err := r.s.guard(); err != nil {
		return err
	}
	target := "system"
	if slot {
		target = "slot"
	}
	if _, err := r.s.reply("setenv xr_arm " + target); err != nil {
		return err
	}
	if err := r.s.env("xr_arm=" + target); err != nil {
		return err
	}
	return r.post(r.s, slot, data, true)
}
func (r *recovery) recoverPrivate(mode string) error {
	if !r.s.privateRAM || !r.viaRAM || sum(r.slot) != slotSHA || sum(r.fw) != imageHash || inspect(r.config) != nil {
		return fmt.Errorf("私有备份或 RAM 身份未通过")
	}
	if mode != "REBUILD" && mode != "CHECK" && mode != "REPAIR" {
		return fmt.Errorf("操作无效")
	}
	want := crc32.ChecksumIEEE(r.slot)
	got, err := r.s.readCRC(true, len(r.slot))
	if err != nil {
		return err
	}
	if got != want {
		again, e := r.s.readCRC(true, len(r.slot))
		if e != nil || again != got {
			return fmt.Errorf("二级两次读取不一致，停止")
		}
		fmt.Println("当前二级与备份不同。")
	} else {
		fmt.Println("二级与原版一致，将跳过二级写入。")
	}
	if mode == "CHECK" {
		fmt.Println("本机身份和二级读取检查结束。未启动网页或写入，停在 U-Boot>。")
		return nil
	}
	if err = r.s.env("recovery_dev_uboot=spi-nand0", "uboot_ofs=0x600000", "recovery_size_uboot=0x100000"); err != nil {
		return err
	}
	if mode == "REBUILD" {
		if err = r.s.env("recovery_mtd=fit", "recovery_ubi_part=ubi"); err != nil {
			return err
		}
		out, e := r.s.reply("printenv recovery_dev")
		if e != nil || !strings.Contains(out, "\"recovery_dev\" not defined") {
			return fmt.Errorf("固件目标不明")
		}
		if r.confirm("将按需恢复二级并清空整个 UBI（包括双槽、环境及未备份数据），重建原单槽。输入 ERASE-UBI 继续 > ") != "ERASE-UBI" {
			return fmt.Errorf("取消，未开始写入")
		}
	}
	if got != want {
		if err = r.privatePost(true, r.slot); err != nil {
			return err
		}
		if v, e := r.s.readCRC(true, len(r.slot)); e != nil || v != want {
			return fmt.Errorf("二级回读失败，禁止继续")
		}
	}
	if mode == "REPAIR" {
		fmt.Println("仅二级核对完成。停在 RAM 控制台，未改系统，不自动启动未知布局。")
		return nil
	}
	// Explicit rebuild never treats an unreadable legacy FIT as permission.
	if err = r.privatePost(false, r.fw); err != nil {
		return err
	}
	r.s.privateRAM = false
	if err = r.s.hold(); err != nil {
		return err
	}
	if !r.s.layoutOK {
		return fmt.Errorf("未确认重建后的 UBI 2.0")
	}
	if v, e := r.s.readCRC(true, len(r.slot)); e != nil || v != want {
		return fmt.Errorf("重启后二级校验未通过")
	}
	if v, e := r.s.readCRC(false, len(r.fw)); e != nil || v != crc32.ChecksumIEEE(r.fw) {
		return fmt.Errorf("重启后系统校验未通过")
	}
	return r.finishLinux()
}
