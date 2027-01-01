// Widget - Notifications, widgets, and system indicators

package main

import (
	"myos/runtime"
	"myos/shell/graphics"
)

const (
	NotificationWidth  = 340
	NotificationHeight = 80
	NotificationMargin = 16
	MaxNotifications   = 5
	NotifDuration      = 5 * runtime.TicksPerSecond // 5s
	NotifAnimTicks     = 300                        // slide length in ticks
)

type Notification struct {
	Title       string
	Message     string
	Icon        []byte
	CreatedAt   uint64  // tick when shown
	DismissedAt uint64  // tick when the slide-out started
	Progress    float64 // animation progress 0.0 to 1.0
	Dismissing  bool
}

var notifications []*Notification

// ShowNotification displays a new notification
func ShowNotification(title, message string, icon []byte) {
	notif := &Notification{
		Title:     title,
		Message:   message,
		Icon:      icon,
		CreatedAt: runtime.Ticks(),
		Progress:  0.0,
	}

	notifications = append([]*Notification{notif}, notifications...)
	if len(notifications) > MaxNotifications {
		notifications = notifications[:MaxNotifications]
	}
}

// UpdateNotifications updates notification animations and removes expired ones.
// now is the tick counter for this frame (runtime.Ticks).
func UpdateNotifications(now uint64) {
	for i := len(notifications) - 1; i >= 0; i-- {
		n := notifications[i]

		if n.Dismissing {
			// Slide back out to the right
			step := float64(now-n.DismissedAt) / float64(NotifAnimTicks)
			if step >= 1.0 {
				removeNotification(i)
				continue
			}
			n.Progress = 1.0 - easeOutCubic(step)
			continue
		}

		if now-n.CreatedAt > NotifDuration {
			// Start dismissing
			n.Dismissing = true
			n.DismissedAt = now
			continue
		}

		if n.Progress < 1.0 {
			// Slide in from the right
			step := float64(now-n.CreatedAt) / float64(NotifAnimTicks)
			if step > 1.0 {
				step = 1.0
			}
			n.Progress = easeOutCubic(step)
		}
	}
}

func removeNotification(index int) {
	notifications = append(notifications[:index], notifications[index+1:]...)
}

// DrawNotifications renders all active notifications
func DrawNotifications(surf *graphics.DrawSurface) {
	theme := graphics.CurrentTheme
	screenW := shell.ScreenW

	for i, n := range notifications {
		// Position from top-right, above the taskbar
		x := screenW - NotificationWidth - NotificationMargin
		y := NotificationMargin + i*(NotificationHeight+8)

		// Animation transform (slide in from right), no translucency
		animX := x + int(float64(NotificationWidth)*(1.0-n.Progress))

		// Toast: surface panel, 1px border, accent edge
		surf.FillRoundedRect(animX, y, NotificationWidth, NotificationHeight, 10, theme.Surface)
		surf.DrawRoundedRect(animX, y, NotificationWidth, NotificationHeight, 10, theme.Border, 1)
		surf.FillRoundedRect(animX, y, 4, NotificationHeight, 2, theme.Accent)

		// Icon
		if n.Icon != nil {
			icX := animX + 16
			icY := y + 16
			surf.FillRoundedRect(icX, icY, 48, 48, 8, theme.SurfaceAlt)
			surf.DrawIcon(icX+16, icY+16, n.Icon, graphics.ColorWhite, graphics.ColorTransparent)
		}

		// Title and message
		surf.DrawText(animX+80, y+16, n.Title, theme.Text)
		surf.DrawText(animX+80, y+40, n.Message, theme.TextMuted)

		// Time-remaining bar
		if !n.Dismissing {
			elapsed := runtime.Ticks() - n.CreatedAt
			remaining := 1.0 - float64(elapsed)/float64(NotifDuration)
			if remaining < 0 {
				remaining = 0
			}
			barW := int(float64(NotificationWidth-32) * remaining)
			if barW > 0 {
				surf.FillRoundedRect(animX+16, y+NotificationHeight-6, barW, 4, 2, theme.Accent)
			}
		}
	}
}

// SystemWidget represents a persistent widget on the desktop
type SystemWidget struct {
	Title      string
	X, Y       int
	W, H       int
	Visible    bool
	UpdateFunc func() string
	Content    string // last string returned by UpdateFunc
	LastUpdate uint64 // tick of the last update
}

var widgets []*SystemWidget

// WidgetUpdateTicks is how often UpdateFunc is re-evaluated.
const WidgetUpdateTicks = runtime.TicksPerSecond

// RegisterWidget adds a system widget (e.g., clock, CPU meter, weather)
func RegisterWidget(title string, x, y, width, height int, updateFunc func() string) *SystemWidget {
	widget := &SystemWidget{
		Title:      title,
		X:          x,
		Y:          y,
		W:          width,
		H:          height,
		Visible:    true,
		UpdateFunc: updateFunc,
	}
	widgets = append(widgets, widget)
	return widget
}

// UpdateWidgets refreshes widget content on a tick interval so the numbers do
// not flicker every frame. now is the tick counter for this frame.
func UpdateWidgets(now uint64) {
	for _, w := range widgets {
		if w.UpdateFunc == nil {
			continue
		}
		if w.LastUpdate == 0 || now-w.LastUpdate >= WidgetUpdateTicks {
			w.LastUpdate = now
			w.Content = w.UpdateFunc()
		}
	}
}

// DrawWidgets renders all registered widgets
func DrawWidgets(surf *graphics.DrawSurface) {
	theme := graphics.CurrentTheme

	for _, w := range widgets {
		if !w.Visible {
			continue
		}

		// Widget card: surface + 1px border, flat title bar
		surf.FillRoundedRect(w.X, w.Y, w.W, w.H, graphics.RadiusWindow, theme.Surface)
		surf.DrawRoundedRect(w.X, w.Y, w.W, w.H, graphics.RadiusWindow, theme.Border, 1)
		surf.FillRoundedRect(w.X, w.Y, w.W, 30, graphics.RadiusControl, theme.SurfaceAlt)
		surf.DrawText(w.X+12, w.Y+8, w.Title, theme.Text)

		// Content
		surf.DrawText(w.X+16, w.Y+40, w.Content, theme.TextMuted)
	}
}

// Example widget update functions
func ClockWidgetUpdate() string {
	if hour, min, sec, ok := runtime.WallClock(); ok {
		return fmtClock(hour, min, sec)
	}
	return "--:--:--"
}

func CPUWidgetUpdate() string {
	// Return CPU usage
	return "CPU: 12%"
}

func MemWidgetUpdate() string {
	// Return memory usage
	return "RAM: 256/512 MB"
}
