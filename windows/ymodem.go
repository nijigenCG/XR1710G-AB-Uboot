package main

import (
	"bytes"
	"errors"
	"fmt"
	"strings"
	"time"
)

const (
	ack        byte = 6
	nak        byte = 21
	can        byte = 24
	eot        byte = 4
	crcRequest byte = 'C'
)

func crc16X(b []byte) uint16 {
	var crc uint16
	for _, v := range b {
		crc ^= uint16(v) << 8
		for i := 0; i < 8; i++ {
			if crc&0x8000 != 0 {
				crc = crc<<1 ^ 0x1021
			} else {
				crc <<= 1
			}
		}
	}
	return crc
}

func frame(seq byte, data []byte, header bool) string {
	n, mark, pad := 1024, byte(2), byte(0x1a)
	if header {
		n, mark, pad = 128, 1, 0
	}
	p := bytes.Repeat([]byte{pad}, n+5)
	p[0], p[1], p[2] = mark, seq, ^seq
	copy(p[3:3+n], data)
	x := crc16X(p[3 : 3+n])
	p[n+3], p[n+4] = byte(x>>8), byte(x)
	return string(p)
}

var errSilence = errors.New("YMODEM 等待响应超时")

func (s *session) signal(limit time.Duration, acceptC bool) (byte, error) {
	end := time.Now().Add(limit)
	for time.Now().Before(end) {
		if len(s.buf) == 0 {
			v, e := s.receive()
			if e != nil {
				return 0, e
			}
			s.buf = v
			if len(v) == 0 {
				continue
			}
		}
		c := s.buf[0]
		s.buf = s.buf[1:]
		switch c {
		case ack, nak:
			return c, nil
		case crcRequest:
			if acceptC {
				return c, nil
			}
		case can:
			return 0, fmt.Errorf("接收端取消传输")
		case '\r', '\n', ' ', '\t':
		default:
			return 0, fmt.Errorf("已离开 YMODEM 握手，停止发送")
		}
	}
	return 0, errSilence
}

func (s *session) packet(p string, canRetry bool) error {
	for retry := 0; retry < 6; retry++ {
		if e := s.send(p); e != nil {
			return e
		}
		r, e := s.signal(4*time.Second, false)
		if e == errSilence && canRetry {
			continue
		}
		if e != nil {
			return e
		}
		if r == ack {
			return nil
		}
	}
	return fmt.Errorf("连续重传失败")
}
func (s *session) ymodem(b []byte) error {
	if len(b) != slotSize || sum(b) != slotSHA {
		return fmt.Errorf("仅允许发送本机已核验二级引导")
	}
	if e := s.sendYmodem(b, slotFile); e != nil {
		return e
	}
	fmt.Println("已核对原版二级引导，908722 字节，CRC32 b29093bc。")
	return nil
}

func (s *session) sendYmodem(b []byte, filename string) error {
	if e := s.ask("loady 0x81800000 115200", "(?i)ready for binary [(]ymodem[)] download to 0x81800000 at 115200 bps[.]*[ \t]*\\r*\\n", 15*time.Second); e != nil {
		return fmt.Errorf("未确认 loady 地址、波特率及启动提示：%w", e)
	}
	c, e := s.signal(12*time.Second, true)
	if e != nil || c != crcRequest {
		return fmt.Errorf("未收到 YMODEM CRC 请求")
	}
	h := fmt.Sprintf("%s\x00%d 0 0\x00", filename, len(b))
	if e = s.packet(frame(0, []byte(h), true), false); e != nil {
		return fmt.Errorf("文件头：%w", e)
	}
	// 2014.04 sets tx_ack on block 0 and may omit the second 'C'.
	c, e = s.signal(220*time.Millisecond, true)
	if e != errSilence && (e != nil || c != crcRequest) {
		return fmt.Errorf("文件头后接收状态异常")
	}
	end := time.Now().Add(9 * time.Minute)
	for off := 0; off < len(b); off += 1024 {
		if time.Now().After(end) {
			return fmt.Errorf("传输时间超限")
		}
		stop := min(off+1024, len(b))
		if e = s.packet(frame(byte(off/1024+1), b[off:stop], false), true); e != nil {
			return fmt.Errorf("第 %d 块：%w", off/1024+1, e)
		}
		if stop%65536 == 0 || stop == len(b) {
			fmt.Printf("串口传输 %d%%  (%d/%d)\n", 100*stop/len(b), stop, len(b))
		}
	}
	if e = s.packet(string([]byte{eot}), false); e != nil {
		return fmt.Errorf("文件结尾：%w", e)
	}
	// AXON's U-Boot base can return ACK ACK C, other receivers ACK C.
	for i := 0; i < 3; i++ {
		c, e = s.signal(6*time.Second, true)
		if e != nil {
			return e
		}
		if c == crcRequest {
			break
		}
		if c != ack {
			return fmt.Errorf("结束握手异常")
		}
	}
	if c != crcRequest {
		return fmt.Errorf("未收到批次结束请求")
	}
	if e = s.packet(frame(0, nil, true), false); e != nil {
		return e
	}
	// Receivers built without USE_YMODEM_LENGTH include the padded last block.
	// The actual byte range is always independently checked by CRC32.
	if e = s.wait("(?i)## Total Size[ ]*=[ ]*0x[0-9a-f]+[ ]*=[ ]*("+fmt.Sprint(len(b))+"|"+fmt.Sprint((len(b)+1023)/1024*1024)+") Bytes", 15*time.Second); e != nil {
		return fmt.Errorf("未确认接收长度，不启动")
	}
	return s.checkRAM(b)
}
func (s *session) serialBoot(slot []byte, attached, verifyOnly bool) error {
	if attached {
		// Never use a blank CR here: it can repeat a previous command.
		if e := s.factoryIdentity(false); e != nil {
			return e
		}
	} else {
		fmt.Println("请现在正常上电，等待原厂 AXON 启动。")
		if e := s.stockPrompt(); e != nil {
			return e
		}
		if e := s.factoryIdentity(false); e != nil {
			return e
		}
	}
	if e := s.confirmLoady(); e != nil {
		return e
	}
	if e := s.ymodem(slot); e != nil {
		return e
	}
	if verifyOnly {
		fmt.Println("演练通过，已停在 ECNT>。未执行 bootm 或刷写。")
		return nil
	}
	return s.launchRAM()
}
func (s *session) launchRAM() error {
	if e := s.send("bootm 0x81802100\r"); e != nil {
		return e
	}
	if e := s.hold(); e != nil {
		return fmt.Errorf("已请求 RAM 启动，未确认二级版本或本机 MAC。停止。%w", e)
	}
	fmt.Println("已从 RAM 启动二级并核对本机 MAC，尚未刷写。")
	return nil
}
func parseStart(raw string) (string, bool) {
	v := strings.ToUpper(strings.TrimSpace(raw))
	switch v {
	case "ECNT", "TEST", "COLD", "TFTP", "DIRECT":
		return v, true
	}
	return "", false
}

func (s *session) confirmLoady() error {
	if e := s.ask("help loady", "(?i)loady - load binary file over serial line [(]ymodem mode[)]", short); e != nil {
		return fmt.Errorf("未确认原厂 loady 命令")
	}
	if e := s.wait(factoryPrompt, short); e != nil {
		return e
	}
	fmt.Println("原厂环境核对通过，正在通过 YMODEM 传入 RAM。请勿操作其它串口程序。")
	return nil
}
