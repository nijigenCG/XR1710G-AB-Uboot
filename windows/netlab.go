package main

import "fmt"

// The lab accepts one bare FIT only. Never pass it to the slot launch or restore path.
func (s *session) netLab(b []byte) error {
	if len(b) != 888674 || sum(b) != "c43e1227623faf3f047f8164088be4fb0e2bed9f98d7e5fa3fdeed69737c62f3" {
		return fmt.Errorf("诊断镜像校验失败")
	}
	if e := s.factoryIdentity(false); e != nil {
		return e
	}
	if e := s.confirmLoady(); e != nil {
		return e
	}
	return s.sendYmodem(b, "xrwan.fit")
}
