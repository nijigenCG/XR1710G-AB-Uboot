package main

import "fmt"

// The lab accepts one bare FIT only. Never pass it to the slot launch or restore path.
func (s *session) netLab(b []byte) error {
	if len(b) != 889186 || sum(b) != "a8617a7afe5d75a464b92f3426c50a374444a0d89af33696a39dcb3a4cf0c13a" {
		return fmt.Errorf("诊断镜像校验失败")
	}
	if e := s.factoryIdentity(false); e != nil {
		return e
	}
	if e := s.confirmLoady(); e != nil {
		return e
	}
	return s.sendYmodem(b, "xrqdma.fit")
}
