// Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
// All rights reserved.
// Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

// Small helpers of the views.

package main

import (
	"fmt"
	"os"
	"strings"
	"time"

	"github.com/charmbracelet/lipgloss"
)

func clampInt(v, lo, hi int) int {
	if v < lo {
		return lo
	}
	if v > hi {
		return hi
	}
	return v
}

func fileExists(p string) bool { fi, err := os.Stat(p); return err == nil && !fi.IsDir() }

func dirExists(p string) bool { fi, err := os.Stat(p); return err == nil && fi.IsDir() }

func formatDur(d time.Duration) string {
	d = d.Round(time.Second)
	if d < time.Minute {
		return fmt.Sprintf("%ds", int(d.Seconds()))
	}
	m := int(d.Minutes())
	s := int(d.Seconds()) - m*60
	if m < 60 {
		return fmt.Sprintf("%dm %02ds", m, s)
	}
	h := m / 60
	m = m % 60
	return fmt.Sprintf("%dh %02dm %02ds", h, m, s)
}

// truncate cuts a line, styled or not, to w columns; "…" marks the cut.
func truncate(s string, w int) string {
	if w < 1 {
		return ""
	}
	// By columns, not bytes: a styled line holds color codes and symbols of
	// several bytes, and a cut at w bytes fell short of w columns, or inside
	// an escape.
	if lipgloss.Width(s) <= w {
		return s
	}
	return lipgloss.NewStyle().MaxWidth(w-1).Render(s) + "…"
}

// layout places a screen in its terminal: the head at the top, the foot (the
// rule and the help) at the bottom with one free line under it, and the body
// between them. A body taller than its room scrolls, with a scrollbar, so that
// its line `focus` stays in view. No line is wider than the terminal.
func (m model) layout(head, body, foot string, focus int) string {
	cut := func(s string, w int) []string {
		lines := strings.Split(strings.TrimSuffix(s, "\n"), "\n")
		for i, l := range lines {
			lines[i] = truncate(l, w)
		}
		return lines
	}
	out, bottom := cut(head, m.width), cut(foot, m.width)
	room := maxInt(1, m.height-len(out)-len(bottom)-1)
	body = strings.TrimRight(body, "\n")
	rows := cut(body, m.width)
	if len(rows) > room {
		start := clampInt(focus-room/2, 0, len(rows)-room)
		rows = strings.Split(scrollView(cut(body, m.width-2), room, start), "\n")
	}
	out = append(out, rows...)
	for len(out) < m.height-len(bottom)-1 {
		out = append(out, "")
	}
	return strings.Join(append(out, bottom...), "\n") + "\n"
}

// cursorLine is the line of a body under the cursor, 0 when none is.
func cursorLine(body string) int {
	for i, l := range strings.Split(body, "\n") {
		if strings.Contains(l, cursorMark) {
			return i
		}
	}
	return 0
}

// padTrunc cuts or right-pads a plain string to exactly w columns (our labels
// are all single-width). Used to keep grid cells a fixed width so nothing wraps
// and a row highlight spans exactly one cell.
func padTrunc(s string, w int) string {
	s = truncate(s, w)
	return s + strings.Repeat(" ", maxInt(0, w-lipgloss.Width(s)))
}
