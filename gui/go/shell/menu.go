// Menu - Start menu with app list, animated in ticks (framerate-independent).

package main

import (
	"myos/runtime"
	"myos/shell/graphics"
)

const (
	MenuWidth    = 260
	MenuItemH    = 44
	MenuPadding  = 16
	MenuDuration = 200 // animation length in ticks (ms)
)

var (
	menuStart     uint64
	menuProgress  float64 // 0.0 to 1.0
	menuAnimating bool
)

// ToggleMenu opens/closes the start menu with animation
func ToggleMenu() {
	shell.MenuOpen = !shell.MenuOpen
	menuStart = runtime.Ticks()
	menuAnimating = true
}

// UpdateMenuAnimation advances the menu open/close animation. now is the
// tick counter for this frame (runtime.Ticks).
func UpdateMenuAnimation(now uint64) {
	if !menuAnimating {
		return
	}

	elapsed := now - menuStart
	progress := float64(elapsed) / float64(MenuDuration)

	if progress >= 1.0 {
		progress = 1.0
		menuAnimating = false
	}

	if shell.MenuOpen {
		menuProgress = easeOutCubic(progress)
	} else {
		menuProgress = 1.0 - easeOutCubic(progress)
	}
}

// DrawMenu renders the start menu
func DrawMenu(surf *graphics.DrawSurface) {
	if !shell.MenuOpen && menuProgress == 0 {
		return
	}
	if shell.ScreenW == 0 || shell.ScreenH == 0 {
		return
	}

	theme := graphics.CurrentTheme
	apps := getApps()
	menuH := len(apps)*MenuItemH + MenuPadding
	mw := MenuWidth
	mx := 8
	my := shell.ScreenH - TaskbarHeight - menuH - 6

	// Slide up from behind the taskbar (transform only, no translucency)
	animY := my + int(float64(menuH)*(1.0-menuProgress))

	// Soft drop shadow
	surf.FillRoundedRect(mx+2, animY+4, mw, menuH, graphics.RadiusWindow, graphics.ShadowColor)

	// Menu background card: opaque surface + 1px border
	surf.FillRoundedRect(mx, animY, mw, menuH, graphics.RadiusWindow, theme.Surface)
	surf.DrawRoundedRect(mx, animY, mw, menuH, graphics.RadiusWindow, theme.Border, 1)

	// App list
	for i, app := range apps {
		itemY := animY + 8 + i*MenuItemH
		itemX := mx + 8
		itemW := mw - 16

		// Hover highlight (selection token)
		if isMouseOver(itemX, itemY, itemW, MenuItemH-8) {
			surf.FillRoundedRect(itemX, itemY, itemW, MenuItemH-8, graphics.RadiusControl, theme.Selection)
		}

		// App icon plate
		icX := itemX + 16
		icY := itemY + 4
		surf.FillRoundedRect(icX, icY, 32, 32, 7, theme.SurfaceAlt)
		surf.DrawIcon(icX+8, icY+8, app.Icon[:], graphics.ColorWhite, graphics.ColorTransparent)

		// App name and description
		surf.DrawText(itemX+58, itemY+4, app.Name, theme.Text)
		surf.DrawText(itemX+58, itemY+21, app.Desc, theme.TextMuted)
	}
}

// IsMenuOpen returns whether the menu is open or animating
func IsMenuOpen() bool {
	return shell.MenuOpen || menuAnimating
}

// GetMenuBounds returns the menu bounds for hit testing
func GetMenuBounds() (int, int, int, int) {
	apps := getApps()
	menuH := len(apps)*MenuItemH + MenuPadding
	mx := 8
	my := shell.ScreenH - TaskbarHeight - menuH - 6
	return mx, my, MenuWidth, menuH
}

// HitTestMenuItem returns the app index at the given position, or -1
func HitTestMenuItem(x, y int) int {
	if !IsMenuOpen() {
		return -1
	}

	apps := getApps()
	menuH := len(apps)*MenuItemH + MenuPadding
	mx := 8
	my := shell.ScreenH - TaskbarHeight - menuH - 6

	for i := range apps {
		itemY := my + 8 + i*MenuItemH
		itemX := mx + 8
		itemW := MenuWidth - 16

		if x >= itemX && x < itemX+itemW && y >= itemY && y < itemY+MenuItemH-8 {
			return i
		}
	}
	return -1
}

func getApps() []*AppEntry {
	// Return the same apps as desktop icons
	apps := []*AppEntry{
		{Name: "Terminal", Desc: "Shell session", Icon: iconTerminal[:], Launch: launchTerminal},
		{Name: "Files", Desc: "Browse the disks", Icon: iconFiles[:], Launch: launchFiles},
		{Name: "System", Desc: "Processes + memory", Icon: iconMonitor[:], Launch: launchSysinfo},
		{Name: "Help", Desc: "Keys and mouse", Icon: iconHelp[:], Launch: launchHelp},
		{Name: "About", Desc: "System information", Icon: iconAbout[:], Launch: launchAbout},
	}
	return apps
}

func isMouseOver(x, y, w, h int) bool {
	// Check if mouse is over the given rect
	mouseX, mouseY := getMousePos()
	return mouseX >= x && mouseX < x+w && mouseY >= y && mouseY < y+h
}

// easeOutCubic gives the menu a subtle decelerating slide.
func easeOutCubic(t float64) float64 {
	return 1 - (1-t)*(1-t)*(1-t)
}
