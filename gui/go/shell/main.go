// MyOS Go Shell - Phase 3 Desktop Shell
// Provides taskbar, start menu, desktop icons, and notifications.
// Visual language mirrors the C GUI theme (gui/theme.h): flat opaque
// surfaces, 1px borders, soft drop shadows, small corner radii.

package main

import (
	"fmt"

	"myos/runtime"
	"myos/shell/graphics"
)

// Window represents a GUI window
type Window struct {
	ID        uint64
	Title     string
	X, Y      int
	W, H      int
	Surface   uintptr
	TitleBarH int
}

// ShellState holds the shell's global state
type ShellState struct {
	ScreenW       int
	ScreenH       int
	TaskbarH      int
	Windows       []*Window
	FocusedWindow *Window
	MenuOpen      bool
	DesktopIcons  []*DesktopIcon
	ScreenSurface uintptr // reused every frame, never reallocated per frame
}

type DesktopIcon struct {
	App     *AppEntry
	X, Y    int
	Hovered bool
}

type AppEntry struct {
	Name   string
	Desc   string
	Icon   []byte
	Launch func()
}

var shell ShellState

func main() {
	// Get framebuffer info
	var w, h, pitch int
	ret := runtime.GetFramebufferInfo(&w, &h, &pitch)
	if ret != 0 {
		// Fallback
		w, h = 1024, 768
	}
	shell.ScreenW = w
	shell.ScreenH = h
	shell.TaskbarH = TaskbarHeight

	fmt.Printf("Go Shell starting at %dx%d\n", w, h)

	// Initialize desktop icons
	initDesktopIcons()

	// Create initial windows
	createTerminalWindow()
	createAboutWindow()

	// Main event loop: update, draw, present.
	for {
		processEvents()
		renderFrame()
		runtime.InvalidateWindow(0, 0, 0, shell.ScreenW, shell.ScreenH)
	}
}

func initDesktopIcons() {
	apps := []*AppEntry{
		{Name: "Terminal", Desc: "Shell session", Icon: iconTerminal[:], Launch: launchTerminal},
		{Name: "Files", Desc: "Browse the disks", Icon: iconFiles[:], Launch: launchFiles},
		{Name: "System", Desc: "Processes + memory", Icon: iconMonitor[:], Launch: launchSysinfo},
		{Name: "Help", Desc: "Keys and mouse", Icon: iconHelp[:], Launch: launchHelp},
		{Name: "About", Desc: "System information", Icon: iconAbout[:], Launch: launchAbout},
	}

	shell.DesktopIcons = make([]*DesktopIcon, len(apps))
	for i, app := range apps {
		shell.DesktopIcons[i] = &DesktopIcon{
			App: app,
			X:   IconMarginX,
			Y:   IconMarginY + i*IconSpacing,
		}
	}
}

func createTerminalWindow() {
	surf := runtime.CreateSurface(800, 600)
	if surf == 0 {
		fmt.Println("Failed to create terminal surface")
		return
	}

	win := &Window{
		ID:    1,
		Title: "MyOS Terminal",
		X:     50, Y: 50,
		W: 800, H: 600,
		Surface:   surf,
		TitleBarH: 30,
	}
	shell.Windows = append(shell.Windows, win)
	shell.FocusedWindow = win

	drawWindowFrame(win)
	drawTerminalContent(win)
	runtime.BlitSurface(surf, win.X, win.Y)
}

func createAboutWindow() {
	surf := runtime.CreateSurface(500, 400)
	if surf == 0 {
		fmt.Println("Failed to create about surface")
		return
	}

	win := &Window{
		ID:    2,
		Title: "About MyOS",
		X:     200, Y: 150,
		W: 500, H: 400,
		Surface:   surf,
		TitleBarH: 30,
	}
	shell.Windows = append(shell.Windows, win)

	drawWindowFrame(win)
	drawAboutContent(win)
	runtime.BlitSurface(surf, win.X, win.Y)
}

// drawWindowFrame paints one window chrome: surface fill, title bar, 1px
// border, and the close button (colors from the theme tokens).
func drawWindowFrame(win *Window) {
	surf := graphics.GetDrawSurface(win.Surface)
	if surf == nil {
		return
	}

	theme := graphics.CurrentTheme

	// Window body
	surf.FillRoundedRect(0, 0, win.W, win.H, graphics.RadiusWindow, theme.Surface)

	// Title bar
	surf.FillRoundedRect(1, 1, win.W-2, win.TitleBarH, graphics.RadiusControl, theme.SurfaceAlt)
	surf.DrawRect(0, 0, win.W-1, win.H-1, theme.Border, 1)

	// Title text
	surf.DrawText(10, 6, win.Title, theme.Text)

	// Close button: danger fill, centered mark
	closeX := win.W - 30
	closeY := (win.TitleBarH - 20) / 2
	surf.FillRoundedRect(closeX, closeY, 20, 20, graphics.RadiusControl, theme.Danger)
	surf.DrawText(closeX+6, closeY+3, "x", graphics.ColorWhite)
}

// drawTerminalContent paints the terminal window client area.
func drawTerminalContent(win *Window) {
	surf := graphics.GetDrawSurface(win.Surface)
	if surf == nil {
		return
	}

	theme := graphics.CurrentTheme
	border := 1
	bodyY := win.TitleBarH + border

	// Client area: terminal background
	surf.FillRect(border, bodyY, win.W-2*border, win.H-bodyY-border, theme.Bg)

	// Prompt and welcome lines
	surf.DrawText(12, bodyY+10, "user@myos:~$ ", theme.Accent)
	surf.DrawText(12, bodyY+28, "Welcome to MyOS Go Shell!", theme.Text)
	surf.DrawText(12, bodyY+46, "Type 'help' for available commands.", theme.TextMuted)
}

// drawAboutContent paints the About window client area.
func drawAboutContent(win *Window) {
	surf := graphics.GetDrawSurface(win.Surface)
	if surf == nil {
		return
	}

	theme := graphics.CurrentTheme
	border := 1
	bodyY := win.TitleBarH + border

	surf.FillRect(border, bodyY, win.W-2*border, win.H-bodyY-border, theme.Surface)

	y := bodyY + 18
	surf.DrawText(20, y, "MyOS - A Multi-Language Operating System", theme.Text)
	y += 30
	surf.DrawText(20, y, "Phase 3: Go Desktop Shell", theme.Accent)
	y += 24
	surf.DrawText(20, y, "Version: 0.3.0", theme.TextMuted)
	y += 24
	surf.DrawText(20, y, "Components:", theme.Text)
	y += 24
	items := []string{
		"  - Taskbar with flat opaque surfaces",
		"  - Subtle, tick-driven start menu",
		"  - Desktop icons with drag-drop",
		"  - Notification toasts",
		"  - System widgets",
		"  - Window management",
	}
	for _, item := range items {
		surf.DrawText(20, y, item, theme.TextMuted)
		y += 20
	}
	y += 16
	surf.DrawText(20, y, "Built with TinyGo for bare metal", theme.TextMuted)
}

func processEvents() {
	// Update input state and all animations from the single tick source so
	// motion stays framerate-independent.
	now := runtime.Ticks()
	UpdateDesktopInput()
	UpdateMenuAnimation(now)
	UpdateNotifications(now)
	UpdateWidgets(now)

	// Yield to the kernel scheduler between frames
	runtime.Gosched()
}

// renderFrame composes one full frame and presents it.
func renderFrame() {
	surf := graphics.GetDrawSurface(screenSurface())
	if surf == nil {
		return
	}

	// Desktop canvas
	surf.FillRect(0, 0, shell.ScreenW, shell.ScreenH, graphics.CurrentTheme.Bg)

	// Desktop icons
	DrawDesktopIcons(surf)

	// Taskbar
	DrawTaskbar(surf)

	// Start menu
	DrawMenu(surf)

	// Notifications
	DrawNotifications(surf)

	// Widgets
	DrawWidgets(surf)

	// Blit the composed frame to the framebuffer
	runtime.BlitSurface(shell.ScreenSurface, 0, 0)
}

// screenSurface returns the full-screen surface, creating it once. Creating a
// surface per frame would leak one kernel surface every frame.
func screenSurface() uintptr {
	if shell.ScreenSurface != 0 {
		return shell.ScreenSurface
	}
	surf := runtime.CreateSurface(shell.ScreenW, shell.ScreenH)
	if surf == 0 {
		return 0
	}
	shell.ScreenSurface = surf
	return surf
}

func launchTerminal() {
	// Launch terminal app
	fmt.Println("Launching Terminal...")
}

func launchFiles() {
	fmt.Println("Launching Files...")
}

func launchSysinfo() {
	fmt.Println("Launching System Monitor...")
}

func launchHelp() {
	fmt.Println("Launching Help...")
}

func launchAbout() {
	fmt.Println("Launching About...")
}

// Icon data (16x16 1bpp, 2 bytes per row = 32 bytes)
var iconTerminal = [32]byte{
	0x00, 0x00, 0xfc, 0x3f, 0x04, 0x20, 0x04, 0x20, 0x04, 0x20, 0x04, 0x10,
	0x04, 0x10, 0x04, 0x10, 0x04, 0x10, 0xfc, 0x3f, 0x00, 0x00, 0x10, 0x08,
	0x20, 0x04, 0x40, 0x02, 0x80, 0x01, 0x00, 0x00,
}

var iconFiles = [32]byte{
	0x00, 0x00, 0x00, 0x00, 0x78, 0x00, 0x48, 0x00, 0x48, 0x08, 0xc8, 0x07,
	0x08, 0x04, 0x08, 0x04, 0x08, 0x04, 0x08, 0x04, 0xff, 0x0f, 0x08, 0x04,
	0x08, 0x04, 0x08, 0x04, 0x08, 0x04, 0xf8, 0x07,
}

var iconAbout = [32]byte{
	0x00, 0x00, 0xfc, 0x3f, 0x04, 0x20, 0x04, 0x20, 0x04, 0x20, 0x04, 0x20,
	0x04, 0x20, 0x84, 0x21, 0xc4, 0x23, 0x84, 0x21, 0x04, 0x20, 0x04, 0x20,
	0x04, 0x20, 0xfc, 0x3f, 0x00, 0x00, 0x00, 0x00,
}

var iconHelp = [32]byte{
	0x00, 0x00, 0x00, 0x00, 0xc0, 0x00, 0x20, 0x01, 0x20, 0x01, 0xc0, 0x00,
	0x80, 0x00, 0x80, 0x00, 0x00, 0x00, 0x80, 0x00, 0x80, 0x00, 0x00, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
}

var iconMonitor = [32]byte{
	0x00, 0x00, 0xfc, 0x3f, 0x04, 0x20, 0xf4, 0x2f, 0x14, 0x28, 0x14, 0x28,
	0x14, 0x28, 0x14, 0x28, 0x14, 0x28, 0xf4, 0x2f, 0x04, 0x20, 0xfc, 0x3f,
	0xc0, 0x03, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
}
