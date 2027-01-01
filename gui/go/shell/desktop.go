// Desktop - Icon grid with drag-and-drop support

package main

import (
	"myos/runtime"
	"myos/shell/graphics"
)

const (
	IconSize     = 84
	IconSpacing  = 96
	IconLabelH   = 24
	IconGridCols = 8
	IconMarginX  = 26
	IconMarginY  = 22
)

var (
	draggedIcon *DesktopIcon
	dragOffsetX int
	dragOffsetY int
	dragging    bool
	pressedIcon *DesktopIcon
	mouseX      int
	mouseY      int
)

// DrawDesktopIcons renders all desktop icons
func DrawDesktopIcons(surf *graphics.DrawSurface) {
	for _, icon := range shell.DesktopIcons {
		if icon == draggedIcon && dragging {
			continue // Draw dragged icon separately
		}
		drawIconAt(surf, icon, icon.X, icon.Y)
	}

	// Draw dragged icon on top, following the pointer
	if dragging && draggedIcon != nil {
		drawIconAt(surf, draggedIcon, mouseX-dragOffsetX, mouseY-dragOffsetY)
	}
}

func drawIconAt(surf *graphics.DrawSurface, icon *DesktopIcon, x, y int) {
	theme := graphics.CurrentTheme
	app := icon.App

	// Hover plate (selection token, opaque)
	if icon.Hovered {
		surf.FillRoundedRect(x, y, IconSize, IconSize+IconLabelH, graphics.RadiusControl, theme.Selection)
	}

	// App icon plate
	icX := x + (IconSize-32)/2
	icY := y + 8
	surf.FillRoundedRect(icX, icY, 32, 32, 7, theme.SurfaceAlt)
	surf.DrawIcon(icX+8, icY+8, app.Icon[:], graphics.ColorWhite, graphics.ColorTransparent)

	// App name and description (truncated to fit)
	name := truncateToWidth(app.Name, IconSize)
	nameW := graphics.TextWidth(name)
	surf.DrawText(x+(IconSize-nameW)/2, y+IconSize+4, name, theme.Text)

	desc := truncateToWidth(app.Desc, IconSize-8)
	descW := graphics.TextWidth(desc)
	surf.DrawText(x+(IconSize-descW)/2, y+IconSize+20, desc, theme.TextMuted)
}

// HandleMouseDown handles mouse down on desktop icons
func HandleMouseDown(x, y int) bool {
	for i := len(shell.DesktopIcons) - 1; i >= 0; i-- {
		icon := shell.DesktopIcons[i]
		if hitTestIcon(icon, x, y) {
			// Start drag
			draggedIcon = icon
			dragOffsetX = x - icon.X
			dragOffsetY = y - icon.Y
			dragging = true
			pressedIcon = icon
			return true
		}
	}
	return false
}

// HandleMouseMove handles mouse move for icon dragging
func HandleMouseMove(x, y int) {
	// Update hover states
	for _, icon := range shell.DesktopIcons {
		icon.Hovered = hitTestIcon(icon, x, y)
	}

	// Dragged icon follows the pointer while dragging (drawn on top)
}

// HandleMouseUp handles mouse up - launch app or drop icon
func HandleMouseUp(x, y int) bool {
	if dragging && draggedIcon != nil {
		// Commit the drop position (clamped to the desktop)
		newX := clampInt(x-dragOffsetX, 0, maxInt(0, shell.ScreenW-IconSize))
		newY := clampInt(y-dragOffsetY, 0, maxInt(0, shell.ScreenH-TaskbarHeight-IconSize-IconLabelH))
		draggedIcon.X = newX
		draggedIcon.Y = newY

		// A press and release on the same icon is a click: launch it
		if pressedIcon == draggedIcon && hitTestIcon(pressedIcon, x, y) {
			if pressedIcon.App.Launch != nil {
				pressedIcon.App.Launch()
			}
		}

		dragging = false
		draggedIcon = nil
		pressedIcon = nil
		return true
	}

	// No drag was in progress: still treat as a click on an icon
	for _, icon := range shell.DesktopIcons {
		if hitTestIcon(icon, x, y) {
			if icon.App.Launch != nil {
				icon.App.Launch()
			}
			return true
		}
	}
	return false
}

// UpdateDesktopInput samples the pointer once per frame and updates hover
// state. Called from processEvents so drawing never queries input itself.
func UpdateDesktopInput() {
	mouseX, mouseY = runtime.GetMousePosition()
	HandleMouseMove(mouseX, mouseY)
}

func hitTestIcon(icon *DesktopIcon, x, y int) bool {
	return x >= icon.X && x < icon.X+IconSize && y >= icon.Y && y < icon.Y+IconSize+IconLabelH
}

// getMousePos returns the pointer position sampled for this frame.
func getMousePos() (int, int) {
	return mouseX, mouseY
}

func clampInt(v, lo, hi int) int {
	if v < lo {
		return lo
	}
	if v > hi {
		return hi
	}
	return v
}

func maxInt(a, b int) int {
	if a > b {
		return a
	}
	return b
}

// ArrangeIcons arranges icons in a grid
func ArrangeIcons() {
	for i, icon := range shell.DesktopIcons {
		col := i % IconGridCols
		row := i / IconGridCols
		icon.X = IconMarginX + col*IconSpacing
		icon.Y = IconMarginY + row*IconSpacing
	}
}
