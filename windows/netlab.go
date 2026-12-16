package main

import "fmt"

// The lab accepts one bare FIT only. Never pass it to the slot launch or restore path.
func (s *session) netLab(b []byte) error {
	if len(b) != 889794 || sum(b) != "db11605af51f4bcd017a249c7f69b42e6338b8e69f7175dfd362a319bc752a3e" {
		return fmt.Errorf("诊断镜像校验失败")
	}
	if e := s.factoryIdentity(false); e != nil {
		return e
	}
	if e := s.confirmLoady(); e != nil {
		return e
	}
	return s.sendYmodem(b, "xrtransfer.fit")
}
