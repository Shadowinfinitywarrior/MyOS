//go:build !tinygo
// +build !tinygo

// Syscall wrappers for Go shell to communicate with MyOS kernel/GUI engine
// This file provides implementations for Linux (testing)

package runtime

import (
	"time"
	"unsafe"
)

// Syscall numbers (must match kernel/syscall.h)
const (
	SYS_GUI_CREATE_SURFACE = 40
	SYS_GUI_BLIT_SURFACE   = 41
	SYS_GUI_INVALIDATE     = 42
	SYS_GUI_GET_FB_INFO    = 43
	SYS_YIELD              = 11
)

// Surface represents a drawing surface
type Surface struct {
	Pixels unsafe.Pointer
	Width  int
	Height int
	Pitch  int
}

// hostSurfaces keeps allocated surfaces alive for the host testing build.
// A surface handle is the 1-based index into this table.
var hostSurfaces []*Surface

// CreateSurface creates a new drawing surface.
// In the host testing build the pixel memory is a plain Go allocation; on bare
// metal (TinyGo) this is implemented in syscall_amd64_tinygo.s and returns the
// kernel surface pointer.
func CreateSurface(width, height int) uintptr {
	if width <= 0 || height <= 0 {
		return 0
	}
	size := width * height * 4
	pixels := make([]byte, size)
	hostSurfaces = append(hostSurfaces, &Surface{
		Pixels: unsafe.Pointer(&pixels[0]),
		Width:  width,
		Height: height,
		Pitch:  width * 4,
	})
	return uintptr(len(hostSurfaces))
}

// BlitSurface blits a surface to the framebuffer at the given position.
func BlitSurface(surface uintptr, x, y int) int32 {
	// For Linux testing, this is a no-op
	// In bare metal, this would call the kernel syscall
	_ = surface
	_ = x
	_ = y
	return 0
}

// InvalidateWindow marks a window region for redraw.
func InvalidateWindow(windowID uint64, x, y, w, h int) int32 {
	// For Linux testing, this is a no-op
	_ = windowID
	_ = x
	_ = y
	_ = w
	_ = h
	return 0
}

// GetFramebufferInfo returns framebuffer dimensions and pitch.
func GetFramebufferInfo(width, height, pitch *int) int32 {
	// Default to 1024x768 for testing
	*width = 1024
	*height = 768
	*pitch = 1024 * 4
	return 0
}

// Yield yields the CPU to other processes
func Yield() {
	// For Linux testing, use Gosched
	// In bare metal, this would be a syscall
}

// Gosched yields the CPU (alias for Yield)
func Gosched() {
	Yield()
}

// GetSurface returns the surface from a handle
func GetSurface(handle uintptr) *Surface {
	if handle == 0 || int(handle) > len(hostSurfaces) {
		return nil
	}
	return hostSurfaces[handle-1]
}

// SetSurfacePixels sets the pixel data for a surface
func SetSurfacePixels(handle uintptr, pixels []byte) {
	surf := GetSurface(handle)
	if surf != nil && surf.Pixels != nil {
		dst := unsafe.Slice((*byte)(surf.Pixels), surf.Width*surf.Height*4)
		copy(dst, pixels)
	}
}

// GetMousePosition returns the current mouse position
// For testing, returns center of screen
func GetMousePosition() (int, int) {
	return 512, 384
}

// TicksPerSecond is the resolution of Ticks (host: milliseconds).
const TicksPerSecond = 1000

// Ticks returns a monotonic tick counter (milliseconds since the epoch on the
// host). Framerate-independent motion should be computed from this, never from
// frame counts. Bare metal reads the kernel timer instead (time_tinygo.go).
func Ticks() uint64 {
	return uint64(time.Now().UnixMilli())
}

// WallClock returns the host wall clock as hour/minute/second.
// Bare metal reads the RTC through SYS_OS_CONTROL (OS_CMD_GET_TIME).
func WallClock() (hour, minute, second int, ok bool) {
	return 0, 0, 0, false
}
