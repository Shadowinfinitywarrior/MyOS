//go:build tinygo
// +build tinygo

// syscall_tinygo.go - Syscall wrappers for MyOS Go shell (TinyGo bare metal)
// Provides high-level syscall wrappers for graphics, input, file I/O, and process management.
// Syscall numbers mirror kernel/syscall.h; the argument order follows the
// kernel dispatch convention (syscall number, then up to six arguments).

package runtime

import (
	"unsafe"
)

// Syscall numbers (must match kernel/syscall.h)
const (
	SYS_EXIT     = 1
	SYS_FORK     = 2
	SYS_READ     = 3
	SYS_WRITE    = 4
	SYS_OPEN     = 5
	SYS_CLOSE    = 6
	SYS_WAIT     = 7
	SYS_EXEC     = 8
	SYS_GETPID   = 9
	SYS_SLEEP    = 10
	SYS_YIELD    = 11
	SYS_KILL     = 12
	SYS_MMAP     = 14
	SYS_MUNMAP   = 15
	SYS_MPROTECT = 16
	SYS_GETCWD   = 17
	SYS_CHDIR    = 18
	SYS_MKDIR    = 19
	SYS_UNLINK   = 20
	SYS_SHMGET   = 21
	SYS_SHMCTL   = 22
	SYS_TIME     = 23
	SYS_GETCHAR  = 24
	SYS_PUTCHAR  = 25
	SYS_PS       = 26
	SYS_UPTIME   = 27
	SYS_EXECVE   = 28
	SYS_REBOOT   = 29
	SYS_SHUTDOWN = 30
	SYS_MEMINFO  = 31
	SYS_READDIR  = 32

	// GUI engine syscalls (the c_gui_* API, gui/c_gui.c)
	SYS_GUI_CREATE_SURFACE   = 40
	SYS_GUI_BLIT_SURFACE     = 41
	SYS_GUI_INVALIDATE       = 42
	SYS_GUI_GET_FB_INFO      = 43
	SYS_GUI_INIT             = 50
	SYS_GUI_CREATE_WINDOW    = 51
	SYS_GUI_DESTROY_WINDOW   = 52
	SYS_GUI_RENDER_FRAME     = 53
	SYS_GUI_SET_FRAMEBUFFER  = 54
	SYS_GUI_WINDOW_COUNT     = 55
	SYS_GUI_PUSH_KEY_EVENT   = 57
	SYS_GUI_PUSH_MOUSE_EVENT = 58
	SYS_GUI_FOCUS_WINDOW     = 59
	SYS_GUI_SET_WINDOW_TITLE = 60
	SYS_GUI_GET_WINDOW_RECT  = 61
	SYS_GUI_SET_WINDOW_RECT  = 62

	// Control-plane syscall (settings, storage, power, time, ...)
	SYS_OS_CONTROL = 65

	// OS_CMD_* opcodes for SYS_OS_CONTROL (kernel/syscall.h)
	OS_CMD_GET_MOUSE = 17
	OS_CMD_GET_TIME  = 33
)

// mmap protection flags
const (
	PROT_READ  = 0x1
	PROT_WRITE = 0x2
	PROT_EXEC  = 0x4
	PROT_NONE  = 0x0
)

// mmap flags
const (
	MAP_SHARED    = 0x01
	MAP_PRIVATE   = 0x02
	MAP_ANONYMOUS = 0x20
	MAP_FIXED     = 0x10
	MAP_ANON      = MAP_ANONYMOUS
	MAP_FAILED    = ^uintptr(0)
)

// open flags
const (
	O_RDONLY    = 0x0000
	O_WRONLY    = 0x0001
	O_RDWR      = 0x0002
	O_CREAT     = 0x0040
	O_TRUNC     = 0x0200
	O_APPEND    = 0x0400
	O_EXCL      = 0x0080
	O_DIRECTORY = 0x10000
)

// seek whence
const (
	SEEK_SET = 0
	SEEK_CUR = 1
	SEEK_END = 2
)

// Error codes (kernel/syscall.h)
const (
	EPERM   = 1
	ENOENT  = 2
	ESRCH   = 3
	EINTR   = 4
	EIO     = 5
	ENXIO   = 6
	E2BIG   = 7
	ENOEXEC = 8
	EBADF   = 9
	ECHILD  = 10
	EAGAIN  = 11
	ENOMEM  = 12
	EACCES  = 13
	EFAULT  = 14
	ENOTBLK = 15
	EBUSY   = 16
	EEXIST  = 17
	EXDEV   = 18
	ENODEV  = 19
	ENOTDIR = 20
	EISDIR  = 21
	EINVAL  = 22
	ENFILE  = 23
	EMFILE  = 24
	ENOTTY  = 25
	ETXTBSY = 26
	EFBIG   = 27
	ENOSPC  = 28
	ESPIPE  = 29
	EROFS   = 30
	EMLINK  = 31
	EPIPE   = 32
	EDOM    = 33
	ERANGE  = 34
	ENOSYS  = 38
)

//go:linkname syscall Syscall
//go:noescape
func syscall(num, a1, a2, a3, a4, a5, a6 uintptr) (r1, r2 uintptr)

//go:noescape
func asm_hlt()

func unreachable() {
	for {
		asm_hlt()
	}
}

// strPtr returns a pointer to the bytes of a Go string. Syscalls that take a
// C string (open, execve, shmget) need the data pointer, not a pointer to the
// string header.
func strPtr(s string) unsafe.Pointer {
	if len(s) == 0 {
		return nil
	}
	return *(*unsafe.Pointer)(unsafe.Pointer(&s))
}

// =============================================================================
// Surfaces (c_gui_create_surface / c_gui_blit_surface)
// =============================================================================

// Surface describes the header of a kernel surface_t (gui/surface.h) so a
// handle returned by CreateSurface can be read back by the shell.
type Surface struct {
	Pixels unsafe.Pointer
	Width  int
	Height int
	Pitch  int
}

// kernelSurface mirrors the leading fields of the kernel surface_t:
// uint32_t *pixels; int w, h, pitch; (damage follows, but is kernel-private).
type kernelSurface struct {
	Pixels unsafe.Pointer
	W      int32
	H      int32
	Pitch  int32
}

// GetSurface converts a surface handle from CreateSurface into a Surface.
func GetSurface(handle uintptr) *Surface {
	if handle == 0 {
		return nil
	}
	ks := (*kernelSurface)(unsafe.Pointer(handle))
	if ks.Pixels == nil {
		return nil
	}
	return &Surface{
		Pixels: ks.Pixels,
		Width:  int(ks.W),
		Height: int(ks.H),
		Pitch:  int(ks.Pitch),
	}
}

// SetSurfacePixels copies pixel data into a surface created by CreateSurface.
func SetSurfacePixels(handle uintptr, pixels []byte) {
	surf := GetSurface(handle)
	if surf == nil || surf.Pixels == nil || len(pixels) == 0 {
		return
	}
	dst := unsafe.Slice((*byte)(surf.Pixels), surf.Width*surf.Height*4)
	copy(dst, pixels)
}

// =============================================================================
// Process Management
// =============================================================================

// Exit terminates the current process
func Exit(code int) {
	syscall(SYS_EXIT, uintptr(code), 0, 0, 0, 0, 0)
	unreachable()
}

// Fork creates a new process
func Fork() (int, error) {
	r1, _ := syscall(SYS_FORK, 0, 0, 0, 0, 0, 0)
	if r1 == ^uintptr(0) {
		return 0, Errno(EAGAIN)
	}
	return int(r1), nil
}

// GetPID returns the current process ID
func GetPID() int {
	r1, _ := syscall(SYS_GETPID, 0, 0, 0, 0, 0, 0)
	return int(r1)
}

// Yield yields the CPU
func Yield() {
	syscall(SYS_YIELD, 0, 0, 0, 0, 0, 0)
}

// Kill sends a signal to a process
func Kill(pid int, sig int) error {
	_, err := syscall(SYS_KILL, uintptr(pid), uintptr(sig), 0, 0, 0, 0)
	if err != 0 {
		return Errno(err)
	}
	return nil
}

// Execve executes a new program
func Execve(path string, argv []string, envv []string) error {
	r1, _ := syscall(SYS_EXEC, uintptr(strPtr(path)), 0, 0, 0, 0, 0)
	if r1 != 0 {
		return Errno(r1)
	}
	return nil
}

// Reboot reboots the system
func Reboot() error {
	_, err := syscall(SYS_REBOOT, 0, 0, 0, 0, 0, 0)
	if err != 0 {
		return Errno(err)
	}
	return nil
}

// Shutdown shuts down the system
func Shutdown() error {
	_, err := syscall(SYS_SHUTDOWN, 0, 0, 0, 0, 0, 0)
	if err != 0 {
		return Errno(err)
	}
	return nil
}

// Uptime returns system uptime in seconds
func Uptime() int {
	r1, _ := syscall(SYS_UPTIME, 0, 0, 0, 0, 0, 0)
	return int(r1)
}

// =============================================================================
// File I/O
// =============================================================================

// Open opens a file
func Open(path string, flags int, mode uint32) (int, error) {
	r1, err := syscall(SYS_OPEN, uintptr(strPtr(path)), uintptr(flags), uintptr(mode), 0, 0, 0)
	if err != 0 {
		return -1, Errno(err)
	}
	if int(r1) < 0 {
		return -1, Errno(^r1 + 1)
	}
	return int(r1), nil
}

// Close closes a file descriptor
func Close(fd int) error {
	_, err := syscall(SYS_CLOSE, uintptr(fd), 0, 0, 0, 0, 0)
	if err != 0 {
		return Errno(err)
	}
	return nil
}

// Read reads from a file descriptor
func Read(fd int, buf []byte) (int, error) {
	if len(buf) == 0 {
		return 0, nil
	}
	r1, err := syscall(SYS_READ, uintptr(fd), uintptr(unsafe.Pointer(&buf[0])), uintptr(len(buf)), 0, 0, 0)
	if err != 0 {
		return 0, Errno(err)
	}
	if int(r1) < 0 {
		return 0, Errno(^r1 + 1)
	}
	return int(r1), nil
}

// Write writes to a file descriptor
func Write(fd int, buf []byte) (int, error) {
	if len(buf) == 0 {
		return 0, nil
	}
	r1, err := syscall(SYS_WRITE, uintptr(fd), uintptr(unsafe.Pointer(&buf[0])), uintptr(len(buf)), 0, 0, 0)
	if err != 0 {
		return 0, Errno(err)
	}
	if int(r1) < 0 {
		return 0, Errno(^r1 + 1)
	}
	return int(r1), nil
}

// =============================================================================
// Memory Management
// =============================================================================

// Mmap maps memory
func Mmap(addr uintptr, length uintptr, prot int, flags int, fd int, offset int64) (uintptr, error) {
	r1, err := syscall(SYS_MMAP, addr, length, uintptr(prot), uintptr(flags), uintptr(fd), uintptr(offset))
	if err != 0 {
		return 0, Errno(err)
	}
	if r1 == MAP_FAILED {
		return 0, Errno(ENOMEM)
	}
	return r1, nil
}

// Munmap unmaps memory
func Munmap(addr uintptr, length uintptr) error {
	_, err := syscall(SYS_MUNMAP, addr, length, 0, 0, 0, 0)
	if err != 0 {
		return Errno(err)
	}
	return nil
}

// Mprotect changes memory protection
func Mprotect(addr uintptr, length uintptr, prot int) error {
	_, err := syscall(SYS_MPROTECT, addr, length, uintptr(prot), 0, 0, 0)
	if err != 0 {
		return Errno(err)
	}
	return nil
}

// =============================================================================
// GUI Syscalls (Go shell -> GUI engine, c_gui_* API)
// =============================================================================

// CreateSurface creates a new drawing surface via the kernel/GUI engine.
// Returns a surface handle (pointer) or 0 on error.
// Implemented in syscall_amd64_tinygo.s
//go:noescape
func CreateSurface(width, height int) uintptr

// BlitSurface blits a surface to the framebuffer at the given position.
// Returns 0 on success, negative on error.
// Implemented in syscall_amd64_tinygo.s
//go:noescape
func BlitSurface(surface uintptr, x, y int) int32

// InvalidateWindow marks a window region for redraw.
// Returns 0 on success, negative on error.
// Implemented in syscall_amd64_tinygo.s
//go:noescape
func InvalidateWindow(windowID uint64, x, y, w, h int) int32

// GetFramebufferInfo returns framebuffer dimensions and pitch.
// Returns 0 on success, negative on error.
// Implemented in syscall_amd64_tinygo.s
//go:noescape
func GetFramebufferInfo(width, height, pitch *int) int32

// GuiInit initializes the GUI engine (c_gui_init).
func GuiInit(width, height int) int32 {
	r1, _ := syscall(SYS_GUI_INIT, uintptr(width), uintptr(height), 0, 0, 0, 0)
	return int32(r1)
}

// CreateWindow creates a new window (c_gui_create_window).
// The title is passed as a UTF-8 C string.
func CreateWindow(title string, x, y, w, h int) uint64 {
	r1, _ := syscall(SYS_GUI_CREATE_WINDOW, uintptr(strPtr(title)), uintptr(x), uintptr(y), uintptr(w), uintptr(h), 0)
	return uint64(r1)
}

// DestroyWindow destroys a window (c_gui_destroy_window)
func DestroyWindow(windowID uint64) int32 {
	r1, _ := syscall(SYS_GUI_DESTROY_WINDOW, uintptr(windowID), 0, 0, 0, 0, 0)
	return int32(r1)
}

// RenderFrame composes and presents one frame (c_gui_render_frame).
func RenderFrame() int32 {
	r1, _ := syscall(SYS_GUI_RENDER_FRAME, 0, 0, 0, 0, 0, 0)
	return int32(r1)
}

// SetFramebuffer sets the GUI engine framebuffer (c_gui_set_framebuffer).
func SetFramebuffer(fb uintptr, width, height, pitch int) int32 {
	r1, _ := syscall(SYS_GUI_SET_FRAMEBUFFER, fb, uintptr(width), uintptr(height), uintptr(pitch), 0, 0)
	return int32(r1)
}

// WindowCount returns the number of live windows (c_gui_window_count).
func WindowCount() int {
	r1, _ := syscall(SYS_GUI_WINDOW_COUNT, 0, 0, 0, 0, 0, 0)
	return int(r1)
}

// FocusWindow focuses a window (c_gui_focus_window)
func FocusWindow(windowID uint64) int32 {
	r1, _ := syscall(SYS_GUI_FOCUS_WINDOW, uintptr(windowID), 0, 0, 0, 0, 0)
	return int32(r1)
}

// SetWindowTitle sets the window title (c_gui_set_window_title)
func SetWindowTitle(windowID uint64, title string) int32 {
	r1, _ := syscall(SYS_GUI_SET_WINDOW_TITLE, uintptr(windowID), uintptr(strPtr(title)), 0, 0, 0, 0)
	return int32(r1)
}

// PushKeyEvent pushes a keyboard event to the GUI event queue
// (c_gui_push_key_event).
func PushKeyEvent(eventType, scancode, ascii byte, modifiers uint32) int32 {
	r1, _ := syscall(SYS_GUI_PUSH_KEY_EVENT, uintptr(eventType), uintptr(scancode), uintptr(ascii), uintptr(modifiers), 0, 0)
	return int32(r1)
}

// PushMouseEvent pushes a mouse event to the GUI event queue
// (c_gui_push_mouse_event).
func PushMouseEvent(eventType byte, x, y int, button byte, delta int) int32 {
	r1, _ := syscall(SYS_GUI_PUSH_MOUSE_EVENT, uintptr(eventType), uintptr(x), uintptr(y), uintptr(button), uintptr(delta), 0)
	return int32(r1)
}

// =============================================================================
// Input
// =============================================================================

// MouseEvent represents a mouse event
type MouseEvent struct {
	Type      uint8 // 4=move, 5=down, 6=up, 7=scroll_v, 8=scroll_h
	X, Y      int32
	Button    uint8
	Delta     int32
	Timestamp uint64
}

// KeyEvent represents a keyboard event
type KeyEvent struct {
	Type      uint8 // 1=down, 2=up, 3=repeat
	Scancode  uint8
	ASCII     uint8
	Modifiers uint32
	Timestamp uint64
}

// GetMouseEvent gets the next mouse event (non-blocking).
// The kernel keeps the pointer event queue internal to the GUI engine; no
// syscall exposes it to user space yet, so this always reports "no event".
// Returns true if an event was retrieved.
func GetMouseEvent(ev *MouseEvent) bool {
	return false
}

// GetKeyEvent gets the next keyboard event (non-blocking).
// Like GetMouseEvent, the keyboard queue is not exposed to user space yet.
// Returns true if an event was retrieved.
func GetKeyEvent(ev *KeyEvent) bool {
	return false
}

// GetMousePosition returns the current mouse position.
// The kernel does not expose pointer coordinates through a syscall, so this
// reports (0,0); the shell should track the pointer from pushed events.
func GetMousePosition() (int, int) {
	return 0, 0
}

// WallClock decodes hour/minute/second from the RTC via SYS_OS_CONTROL
// (OS_CMD_GET_TIME). ok is false when the RTC could not be read.
func WallClock() (hour, minute, second int, ok bool) {
	r1, _ := syscall(SYS_OS_CONTROL, OS_CMD_GET_TIME, 0, 0, 0, 0, 0)
	if r1 == ^uintptr(0) {
		return 0, 0, 0, false
	}
	return int(r1 >> 16 & 0xFF), int(r1 >> 8 & 0xFF), int(r1 & 0xFF), true
}

// =============================================================================
// Shared Memory
// =============================================================================

// ShmGet creates or opens a shared memory segment
func ShmGet(name string, size int) (int, error) {
	r1, err := syscall(SYS_SHMGET, uintptr(strPtr(name)), uintptr(size), 0, 0, 0, 0)
	if err != 0 {
		return -1, Errno(err)
	}
	if int(r1) < 0 {
		return -1, Errno(^r1 + 1)
	}
	return int(r1), nil
}

// ShmCtl controls a shared memory segment
func ShmCtl(fd int, cmd int, arg uintptr) (int, error) {
	r1, err := syscall(SYS_SHMCTL, uintptr(fd), uintptr(cmd), arg, 0, 0, 0)
	if err != 0 {
		return -1, Errno(err)
	}
	if int(r1) < 0 {
		return -1, Errno(^r1 + 1)
	}
	return int(r1), nil
}

// =============================================================================
// Console I/O
// =============================================================================

// PutChar writes a character to console
func PutChar(c byte) {
	syscall(SYS_PUTCHAR, uintptr(c), 0, 0, 0, 0, 0)
}

// GetChar reads a character from console
func GetChar() byte {
	r1, _ := syscall(SYS_GETCHAR, 0, 0, 0, 0, 0, 0)
	return byte(r1)
}

// WriteString writes a string to stdout
func WriteString(s string) (int, error) {
	if len(s) == 0 {
		return 0, nil
	}
	return Write(1, unsafe.Slice((*byte)(strPtr(s)), len(s)))
}

// =============================================================================
// Printf-style output (minimal)
// =============================================================================

// Print prints to console
func Print(args ...interface{}) {
	for _, arg := range args {
		switch v := arg.(type) {
		case string:
			WriteString(v)
		case int:
			WriteString(itoa(v))
		case byte:
			PutChar(v)
		}
	}
}

// Println prints to console with newline
func Println(args ...interface{}) {
	Print(args...)
	PutChar('\n')
}

// Printf prints formatted string (minimal implementation)
func Printf(format string, args ...interface{}) {
	i := 0
	for i < len(format) {
		if format[i] == '%' && i+1 < len(format) {
			i++
			switch format[i] {
			case 's':
				if len(args) > 0 {
					if s, ok := args[0].(string); ok {
						WriteString(s)
					}
					args = args[1:]
				}
			case 'd':
				if len(args) > 0 {
					if n, ok := args[0].(int); ok {
						WriteString(itoa(n))
					}
					args = args[1:]
				}
			case 'c':
				if len(args) > 0 {
					if c, ok := args[0].(byte); ok {
						PutChar(c)
					}
					args = args[1:]
				}
			case 'x':
				if len(args) > 0 {
					if n, ok := args[0].(int); ok {
						WriteString(itox(n))
					}
					args = args[1:]
				}
			default:
				PutChar('%')
				PutChar(format[i])
			}
		} else {
			PutChar(format[i])
		}
		i++
	}
}

// itoa converts an integer to a string
func itoa(n int) string {
	if n == 0 {
		return "0"
	}
	buf := make([]byte, 20)
	i := len(buf)
	neg := n < 0
	if neg {
		n = -n
	}
	for n > 0 {
		i--
		buf[i] = byte('0' + n%10)
		n /= 10
	}
	if neg {
		i--
		buf[i] = '-'
	}
	return string(buf[i:])
}

// itox converts an integer to hex string
func itox(n int) string {
	if n == 0 {
		return "0"
	}
	buf := make([]byte, 16)
	i := len(buf)
	for n > 0 {
		i--
		d := n & 0xf
		if d < 10 {
			buf[i] = byte('0' + d)
		} else {
			buf[i] = byte('a' + d - 10)
		}
		n >>= 4
	}
	return string(buf[i:])
}

// =============================================================================
// Error handling
// =============================================================================

// Errno represents a system call error
type Errno uintptr

func (e Errno) Error() string {
	return "syscall error " + itoa(int(e))
}
