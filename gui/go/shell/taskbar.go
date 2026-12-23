// Taskbar - Flat opaque taskbar with start button, window buttons, and system tray.
// Colors mirror the TH_TASKBAR / TH_TASKBAR_EDGE tokens in gui/theme.h.

package main

import (
	"myos/runtime"
	"myos/shell/graphics"
)

const (
	TaskbarHeight = 44
	StartBtnWidth = 92
	TaskBtnHeight = 32
	TaskBtnMax    = 8
	TaskBtnGap    = 8
)

// DrawTaskbar renders the taskbar
func DrawTaskbar(surf *graphics.DrawSurface) {
	if shell.ScreenW == 0 || shell.ScreenH == 0 {
		return
	}

	theme := graphics.CurrentTheme

	// Taskbar rectangle
	y := shell.ScreenH - TaskbarHeight

	// Opaque surface panel, 1px top edge (no translucency)
	surf.FillRect(0, y, shell.ScreenW, TaskbarHeight, theme.Surface)
	surf.FillRect(0, y, shell.ScreenW, 1, theme.Border)

	// Start button
	drawStartButton(surf)

	// Task buttons (one per window)
	drawTaskButtons(surf)

	// System tray (clock, uptime)
	drawSystemTray(surf)
}

func drawStartButton(surf *graphics.DrawSurface) {
	x := 8
	y := shell.ScreenH - TaskbarHeight + 6
	w := StartBtnWidth - 8
	h := TaskbarHeight - 12

	// Accent fill; hover/open variant uses the lighter accent token
	bgColor := graphics.CurrentTheme.Accent
	if shell.MenuOpen {
		bgColor = graphics.CurrentTheme.AccentHover
	}
	surf.FillRoundedRect(x, y, w, h, graphics.RadiusControl, bgColor)

	// Start icon (terminal glyph) in a 16px slot
	iconX := x + 9
	iconY := y + (h-16)/2
	surf.DrawIcon(iconX, iconY, iconTerminal[:], graphics.ColorWhite, graphics.ColorTransparent)

	// "Start" text
	textX := x + 32
	textY := y + (h-15)/2
	surf.DrawText(textX, textY, "Start", graphics.ColorWhite)
}

func drawTaskButtons(surf *graphics.DrawSurface) {
	theme := graphics.CurrentTheme
	x := StartBtnWidth + 12
	y := shell.ScreenH - TaskbarHeight + (TaskbarHeight-TaskBtnHeight)/2
	maxRight := shell.ScreenW - trayWidth() - 12

	btnW := (maxRight - x - (TaskBtnMax-1)*TaskBtnGap) / TaskBtnMax
	if btnW < 80 {
		btnW = 80
	}

	for i, win := range shell.Windows {
		if i >= TaskBtnMax {
			break
		}

		btnX := x + i*(btnW+TaskBtnGap)
		btnY := y
		if btnX+btnW > shell.ScreenW {
			break
		}

		// Raised surface row; the focused row keeps the accent edge marker
		surf.FillRoundedRect(btnX, btnY, btnW, TaskBtnHeight, graphics.RadiusControl, theme.SurfaceAlt)

		if shell.FocusedWindow == win {
			surf.FillRoundedRect(btnX+3, btnY+6, 3, TaskBtnHeight-12, 2, theme.Accent)
		}

		// Window title (truncated to fit)
		avail := btnW - 16
		title := truncateToWidth(win.Title, avail)

		textColor := theme.TextMuted
		if shell.FocusedWindow == win {
			textColor = theme.Text
		}
		surf.DrawText(btnX+12, btnY+(TaskBtnHeight-15)/2, title, textColor)
	}
}

func drawSystemTray(surf *graphics.DrawSurface) {
	theme := graphics.CurrentTheme
	trayY := shell.ScreenH - TaskbarHeight + 14

	// Clock (RTC when the kernel exposes one)
	if hour, min, sec, ok := runtime.WallClock(); ok {
		clockStr := fmtClock(hour, min, sec)
		clockX := shell.ScreenW - 18 - graphics.TextWidth(clockStr)
		surf.DrawText(clockX, trayY, clockStr, theme.Text)
	}

	// Uptime
	uptimeStr := getUptimeString()
	uptimeX := shell.ScreenW - 18 - graphics.TextWidth(uptimeStr)
	surf.DrawText(uptimeX, trayY+15, uptimeStr, theme.TextMuted)
}

// trayWidth reserves room for the uptime string in the taskbar.
func trayWidth() int {
	uptimeStr := getUptimeString()
	return graphics.TextWidth(uptimeStr) + 24
}

// fmtClock formats an RTC time as HH:MM:SS.
func fmtClock(hour, min, sec int) string {
	return pad2(hour) + ":" + pad2(min) + ":" + pad2(sec)
}

// pad2 formats n as at least two decimal digits ("07").
func pad2(n int) string {
	if n < 0 || n > 99 {
		return "--"
	}
	if n < 10 {
		return "0" + formatInt(n)
	}
	return formatInt(n)
}

// formatInt formats a non-negative int in base 10.
func formatInt(n int) string {
	if n == 0 {
		return "0"
	}
	neg := n < 0
	if neg {
		n = -n
	}
	buf := make([]byte, 0, 12)
	for n > 0 {
		buf = append([]byte{byte('0' + n%10)}, buf...)
		n /= 10
	}
	if neg {
		return "-" + string(buf)
	}
	return string(buf)
}

// getUptimeString formats the kernel tick counter as "42m up".
func getUptimeString() string {
	secs := runtime.Ticks() / uint64(runtime.TicksPerSecond)
	return formatUptime(secs)
}

func formatUptime(secs uint64) string {
	const (
		perMin  = 60
		perHour = 60 * perMin
		perDay  = 24 * perHour
	)
	days := secs / perDay
	hours := (secs % perDay) / perHour
	mins := (secs % perHour) / perMin

	switch {
	case days > 0:
		return formatInt(int(days)) + "d " + formatInt(int(hours)) + "h up"
	case hours > 0:
		return formatInt(int(hours)) + "h " + formatInt(int(mins)) + "m up"
	default:
		return formatInt(int(mins)) + "m up"
	}
}

// truncateToWidth shortens s so it fits within maxW pixels, adding an
// ellipsis when characters are dropped.
func truncateToWidth(s string, maxW int) string {
	if graphics.TextWidth(s) <= maxW {
		return s
	}
	for len(s) > 1 && graphics.TextWidth(s+"...") > maxW {
		s = s[:len(s)-1]
	}
	return s + "..."
}
