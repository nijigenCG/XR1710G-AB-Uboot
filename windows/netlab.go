package main

import "fmt"

// The lab accepts one bare FIT only. Never pass it to the slot launch or restore path.
func (s *session) netLab(b []byte) error {
	if len(b) != 889778 || sum(b) != "9e7b6fbff031727a28510c825cd499a0ce3c6358fe9e837bf4216590e2d66d92" {
		return fmt.Errorf("诊断镜像校验失败")
	}
	if e := s.factoryIdentity(false); e != nil {
		return e
	}
	if e := s.confirmLoady(); e != nil {
		return e
	}
	return s.sendYmodem(b, "xrhttp.fit")
}
