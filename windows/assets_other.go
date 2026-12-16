//go:build !windows

package main

import "os"

func readAsset(n string) ([]byte, error) { return os.ReadFile(n) }
