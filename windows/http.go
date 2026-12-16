package main

import (
	"bytes"
	"context"
	"fmt"
	"io"
	"net"
	"net/http"
	"strings"
	"time"
)

const baseURL = "http://192.168.255.1"

func isolatedClient() *http.Client {
	d := net.Dialer{LocalAddr: &net.TCPAddr{IP: net.ParseIP("192.168.255.2")}, Timeout: 2 * time.Second}
	return &http.Client{Transport: &http.Transport{DialContext: d.DialContext, DisableKeepAlives: true, Proxy: nil},
		CheckRedirect: func(*http.Request, []*http.Request) error { return http.ErrUseLastResponse }, Timeout: 120 * time.Second}
}
func page(c *http.Client) bool {
	ctx, cancel := context.WithTimeout(context.Background(), 3*time.Second)
	defer cancel()
	req, _ := http.NewRequestWithContext(ctx, "GET", baseURL+"/", nil)
	res, e := c.Do(req)
	if e != nil {
		return false
	}
	defer res.Body.Close()
	b, e := io.ReadAll(io.LimitReader(res.Body, 256*1024))
	return e == nil && res.StatusCode == 200 && bytes.Contains(b, []byte("<title>XR1710G Recovery Mode</title>"))
}
func startWeb(s *session, c *http.Client, viaRAM bool) error {
	for attempt := 0; attempt < 2; attempt++ {
		if attempt > 0 {

			fmt.Println("自动模式未连通，尚未上传。临时切换 GDM4 万兆 LAN 专用模式并重新训练。")
			if e := s.send("\x03"); e != nil {
				return e
			}
			if e := s.wait("Abort by user", short); e != nil {
				return e
			}
			if e := s.wait(prompt, short); e != nil {
				return e
			}
			if _, e := s.reply("setenv recovery_port 10g"); e != nil {
				return e
			}
			if e := s.env("recovery_port=10g"); e != nil {
				return e
			}
		}
		if e := s.ask("http_recovery", "HTTP recovery server listening on http://192[.]168[.]255[.]1/", 60*time.Second); e != nil {
			return e
		}
		for i := 0; i < 7; i++ {
			if page(c) {
				return nil
			}
			time.Sleep(time.Second)
		}
	}
	return fmt.Errorf("恢复页未匹配，没有发送镜像。检查直连地址 192.168.255.2/24 和 LAN 端口")
}
func upload(c *http.Client, slot bool, b []byte) error {
	path, want := "/upload/firmware?layout=2.0", imageHash
	if slot {
		path, want = "/upload/uboot", slotSHA
	}
	if sum(b) != want {
		return fmt.Errorf("镜像与目标不匹配")
	}
	req, e := http.NewRequest(http.MethodPost, baseURL+path, bytes.NewReader(b))
	if e != nil {
		return e
	}
	req.GetBody = nil
	req.Header.Set("Content-Type", "application/octet-stream")
	res, e := c.Do(req)
	if e != nil {
		return e
	}
	defer res.Body.Close()
	out, e := io.ReadAll(io.LimitReader(res.Body, 65536))
	if e != nil || res.StatusCode != 200 || bytes.Contains(out, []byte("Upload Failed")) {
		return fmt.Errorf("HTTP 未确认")
	}
	return nil
}
func postImage(s *session, slot bool, b []byte, viaRAM bool) error {
	c := isolatedClient()
	defer c.CloseIdleConnections()
	if e := startWeb(s, c, viaRAM); e != nil {
		return e
	}
	fmt.Println("已匹配恢复页。即将上传，请勿断电。上传中断不会自动重试。")
	done := make(chan error, 1)
	s.buf = ""
	go func() { done <- upload(c, slot, b) }()
	ok := fmt.Sprintf("httpd: post finished, %d/%d bytes received", len(b), len(b))
	finish := time.Now().Add(6 * time.Minute)
	received := false
	for time.Now().Before(finish) {
		select {
		case err := <-done:
			if err != nil {
				fmt.Println("HTTP 响应异常，继续等待串口写入结果。")
			}
			done = nil
		default:
		}
		part, e := s.receive()
		if e != nil {
			break
		}
		s.buf += part
		if strings.Contains(s.buf, "Flashing failed:") {
			return fmt.Errorf("引导程序报告写入失败，禁止重复提交，请现场检查")
		}
		if strings.Contains(s.buf, ok) {
			received = true
		}
		if s.privateRAM && slot && received && strings.Contains(s.buf, "XR3 SLOT WRITTEN") {
			return s.wait(prompt, 30*time.Second)
		}
		if i := strings.Index(s.buf, "Flashing complete. Rebooting in "); received && i >= 0 && !(s.privateRAM && slot) {
			s.buf = s.buf[i+len("Flashing complete. Rebooting in "):]
			return nil
		}
		if len(s.buf) > 8192 {
			s.buf = s.buf[len(s.buf)-4096:]
		}
	}
	return fmt.Errorf("写入结果未知，保持供电，检查串口。禁止自动重试")
}
