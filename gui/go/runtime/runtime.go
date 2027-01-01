//go:build !tinygo
// +build !tinygo

// Minimal runtime for bare-metal Go shell
// This package provides the bare minimum for a Go program to run without the standard library.

package runtime

// asm_hlt is a placeholder for the hlt instruction
func asm_hlt() {}

// unreachable marks code that should never be reached
func unreachable() {
	for {
		asm_hlt()
	}
}
