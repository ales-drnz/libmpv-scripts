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
	return lipgloss.NewStyle().MaxWidth(w).Render(s)
}

// anchorBottom pins `footer` to the bottom rows of the terminal by padding the
// gap between it and `body` with blank lines, so the help bar keeps its position
// no matter how tall the content above it is. Used by the variable-height
// screens (select / dashboard / verify); the scroll-window screens already fill
// the height themselves.
func (m model) anchorBottom(body, footer string) string {
	body = strings.TrimRight(body, "\n")
	// bottomMargin keeps the help bar off the very last terminal row, mirroring
	// the breathing room it has above (the rule + gap), so it doesn't read as
	// glued to the bottom edge.
	const bottomMargin = 1
	pad := m.height - lipgloss.Height(body) - lipgloss.Height(footer) - bottomMargin + 1
	if pad < 1 {
		pad = 1
	}
	return body + strings.Repeat("\n", pad) + footer + strings.Repeat("\n", bottomMargin)
}

// padTrunc truncates or right-pads a plain string to exactly w display cells
// (rune-counted; our labels are all single-width). Used to keep grid cells a
// fixed width so nothing wraps and a row highlight spans exactly one cell.
func padTrunc(s string, w int) string {
	r := []rune(s)
	if len(r) > w {
		return string(r[:w])
	}
	return s + strings.Repeat(" ", w-len(r))
}
