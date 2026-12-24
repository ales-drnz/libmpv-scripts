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

// w is the width of the screens: the terminal without a column at each side.
func (m model) w() int { return maxInt(1, m.width-2) }

// head is the top of every screen: the tabs, and a title when it has one.
func (m model) head(title string) string {
	h := renderHeader(m.tabOf(m.screen), m.w(), !m.idle(), m.depVers["LIBMPV_RELEASE"])
	if title != "" {
		h += "\n" + title
	}
	if m.height >= 24 {
		h += "\n "
	}
	return h
}

// foot is the bottom of every screen: a line for what is going on with the
// main action at its end, and the keys.
func (m model) foot(left, right string) string {
	f := hrule(m.w()) + "\n" + ends(truncate(left, m.w()-lipgloss.Width(right)-1), right, m.w()) + "\n"
	if m.height >= 24 {
		f += "\n"
	}
	return f + m.helpLine()
}

// ends puts two texts at the ends of a line.
func ends(left, right string, w int) string {
	return left + strings.Repeat(" ", maxInt(1, w-lipgloss.Width(left)-lipgloss.Width(right))) + right
}

// room is the number of lines between a head and a foot, with a free one under
// the foot.
func (m model) room(head, foot string) int {
	return maxInt(1, m.height-lipgloss.Height(head)-lipgloss.Height(foot)-1)
}

// layout places a screen in its terminal: the head at the top, the foot at the
// bottom, and the body between them, drawn for the width it is given. A body
// taller than its room scrolls, with a scrollbar: from the line `from`, or
// around the row under the cursor when it is -1.
func (m model) layout(head string, body func(w int) string, foot string, from int) string {
	fit := func(s string, w int) []string {
		lines := strings.Split(s, "\n")
		for i, l := range lines {
			lines[i] = truncate(l, w)
		}
		return lines
	}
	w, room := m.w(), m.room(head, foot)
	rows := fit(strings.TrimRight(body(w), "\n"), w)
	if len(rows) > room {
		rows = fit(strings.TrimRight(body(w-2), "\n"), w-2)
		if from < 0 {
			from = cursorLine(rows) - room/2
		}
		rows = strings.Split(scrollView(rows, room, clampInt(from, 0, maxInt(0, len(rows)-room)), w), "\n")
	}
	for len(rows) < room {
		rows = append(rows, "")
	}
	out := append(append(fit(head, w), rows...), fit(foot, w)...)
	for i, l := range out {
		if l != "" {
			out[i] = " " + l
		}
	}
	return strings.Join(out, "\n") + "\n"
}

// cursorLine is the row under the cursor, 0 when there is none.
func cursorLine(rows []string) int {
	for i, l := range rows {
		if strings.Contains(l, cursorMark) {
			return i
		}
	}
	return 0
}

// seg is a piece of a row, with its style.
type seg struct {
	text  string
	style lipgloss.Style
}

// line draws a row of a list, w columns wide: the pieces from the left, and
// one at the right end when there is room for it. The row under the cursor has
// a mark and a background, which the pieces with one of their own keep.
func line(w int, cursor bool, left []seg, right seg) string {
	draw := func(s seg) string {
		if _, none := s.style.GetBackground().(lipgloss.NoColor); cursor && none {
			s.style = s.style.Background(cSel)
		}
		return s.style.Render(s.text)
	}
	mark := seg{"  ", accentStyle}
	if cursor {
		mark.text = cursorMark + " "
	}
	out := draw(mark)
	for _, s := range left {
		if room := w - 1 - lipgloss.Width(out); lipgloss.Width(s.text) > room {
			s.text = truncate(s.text, room)
		}
		if s.text != "" {
			out += draw(s)
		}
	}
	gap := w - 1 - lipgloss.Width(out) - lipgloss.Width(right.text)
	if gap < 1 {
		gap, right.text = maxInt(0, w-1-lipgloss.Width(out)), ""
	}
	return out + draw(seg{strings.Repeat(" ", gap), textStyle}) + draw(seg{right.text + " ", right.style})
}

// heading is the title of a list, with a note after it.
func heading(title, note string) string {
	s := titleStyle.Foreground(cDim).Render(title)
	if note != "" {
		s += faintStyle.Render("   " + note)
	}
	return s
}

// divider is a rule with a title in it, and a note at its end.
func divider(title, note string, w int) string {
	rule := lipgloss.NewStyle().Foreground(cBorder)
	left := rule.Render("── ") + titleStyle.Render(title) + " "
	if note != "" {
		note = " " + note
	}
	return left + rule.Render(strings.Repeat("─", maxInt(1, w-lipgloss.Width(left)-lipgloss.Width(note)))) + note
}

// pill is a button: filled when it can be used, or when it is the one chosen.
func pill(label string, c lipgloss.Color, on bool) string {
	if on {
		return lipgloss.NewStyle().Bold(true).Foreground(cBg).Background(c).Padding(0, 2).Render(label)
	}
	return lipgloss.NewStyle().Foreground(cDim).Background(cBorder).Padding(0, 2).Render(label)
}

// padTrunc cuts or right-pads a plain string to exactly w columns (our labels
// are all single-width). Used to keep grid cells a fixed width so nothing wraps
// and a row highlight spans exactly one cell.
func padTrunc(s string, w int) string {
	s = truncate(s, w)
	return s + strings.Repeat(" ", maxInt(0, w-lipgloss.Width(s)))
}
