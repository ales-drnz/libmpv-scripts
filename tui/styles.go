// Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
// All rights reserved.
// Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

package main

import (
	"fmt"
	"strings"

	"github.com/charmbracelet/lipgloss"
)

// ── Palette ──────────────────────────────────────────────────────────────────
// A cohesive, calm "midnight" palette (Tokyo-Night-ish). Colors are truecolor
// hex; lipgloss degrades them to the nearest 256-color on terminals that lack
// truecolor, so they stay readable everywhere.
var (
	cAccent  = lipgloss.Color("#7DCFFF") // primary — cyan
	cAccent2 = lipgloss.Color("#BB9AF7") // secondary — violet
	cText    = lipgloss.Color("#C0CAF5") // body text
	cDim     = lipgloss.Color("#7A82A8") // muted grey-blue
	cFaint   = lipgloss.Color("#565F89") // even fainter (disabled)
	cOK      = lipgloss.Color("#9ECE6A") // green
	cWarn    = lipgloss.Color("#E0AF68") // amber
	cInfo    = lipgloss.Color("#7DCFFF") // cyan (info)
	cFail    = lipgloss.Color("#F7768E") // red
	cRun     = lipgloss.Color("#7AA2F7") // running — blue
	cCancel  = lipgloss.Color("#FF9E64") // orange
	cBorder  = lipgloss.Color("#3B4261") // panel borders
	// The background of the row under the cursor: named for the terminals with
	// fewer colors too, where the nearest one is a bright cyan.
	cSel     = lipgloss.CompleteColor{TrueColor: "#283457", ANSI256: "237", ANSI: "0"}
	cSelText = lipgloss.Color("#FFFFFF") // near-white on selection
	cBg      = lipgloss.Color("#1A1B26") // app background (dark text on a filled pill)
)

// ── Core text styles (names referenced across the app) ───────────────────────
var (
	titleStyle = lipgloss.NewStyle().Bold(true).Foreground(cAccent)
	dimStyle   = lipgloss.NewStyle().Foreground(cDim)
	faintStyle = lipgloss.NewStyle().Foreground(cFaint)
	textStyle  = lipgloss.NewStyle().Foreground(cText)

	accentStyle = lipgloss.NewStyle().Foreground(cAccent)
	// brightStyle is the text of the row under the cursor, chipStyle the piece
	// of it the keys act on.
	brightStyle = lipgloss.NewStyle().Foreground(cSelText).Bold(true)
	chipStyle   = lipgloss.NewStyle().Background(cAccent).Foreground(cBg).Bold(true)

	// hdrStyle styles a section header inside a column.
	hdrStyle = lipgloss.NewStyle().Bold(true).Foreground(cAccent2)

	logStyle = lipgloss.NewStyle().Foreground(lipgloss.Color("#8089B3"))

	okStyle   = lipgloss.NewStyle().Foreground(cOK)
	warnStyle = lipgloss.NewStyle().Foreground(cWarn)
	failStyle = lipgloss.NewStyle().Foreground(cFail)
)

// spinnerFrames is a smooth Braille spinner.
var spinnerFrames = []string{"⠋", "⠙", "⠹", "⠸", "⠼", "⠴", "⠦", "⠧", "⠇", "⠏"}

// The marks of what can be selected or switched on.
const (
	markOff  = "○"
	markOn   = "●"
	markPart = "◐" // some of a section
	markNA   = "·" // not on this computer
)

// cursorMark starts the row under the cursor. The layout looks for it to keep
// that row on screen.
const cursorMark = "▌"

var keyCapStyle = lipgloss.NewStyle().Foreground(cAccent).Bold(true)

// hrule renders a full-width dim horizontal rule.
func hrule(width int) string {
	return lipgloss.NewStyle().Foreground(cBorder).Render(strings.Repeat("─", maxInt(width, 1)))
}

// ── Scrollbar ────────────────────────────────────────────────────────────────
var (
	scrollThumbStyle = lipgloss.NewStyle().Foreground(cAccent)
	scrollTrackStyle = lipgloss.NewStyle().Foreground(cBorder)
)

// scrollbar builds a vertical scrollbar as `height` single-cell rows for a list
// of `total` items showing `height` of them starting at `offset`. The thumb's
// size and position reflect how much of the list is visible and where. Returns
// nil when everything fits — there's nothing to scroll.
func scrollbar(total, height, offset int) []string {
	if height <= 0 || total <= height {
		return nil
	}
	thumb := height * height / total
	if thumb < 1 {
		thumb = 1
	}
	maxPos := height - thumb
	pos := 0
	if maxOff := total - height; maxOff > 0 {
		pos = clampInt(offset*maxPos/maxOff, 0, maxPos)
	}
	col := make([]string, height)
	for i := range col {
		if i >= pos && i < pos+thumb {
			col[i] = scrollThumbStyle.Render("┃")
		} else {
			col[i] = scrollTrackStyle.Render("│")
		}
	}
	return col
}

// scrollView shows `height` of the lines from `offset`, w columns wide with the
// scrollbar in the last one. The lines are at most w-2 columns wide.
func scrollView(lines []string, height, offset, w int) string {
	bar := scrollbar(len(lines), height, offset)
	rows := make([]string, height)
	for i := range rows {
		if n := offset + i; n >= 0 && n < len(lines) {
			rows[i] = lines[n]
		}
		if bar != nil {
			rows[i] += strings.Repeat(" ", maxInt(0, w-1-lipgloss.Width(rows[i]))) + bar[i]
		}
	}
	return strings.Join(rows, "\n")
}

// renderHeader draws the name, the release of libmpv and the tabs, over a
// rule. The tabs are dark when they cannot be switched.
func renderHeader(active, width int, locked bool, release string) string {
	brand := titleStyle.Render("◆ libmpv")
	if release != "" {
		release = faintStyle.Render(" " + release)
	}
	var strip string
	for i, t := range tabs {
		num, name := faintStyle, dimStyle
		switch {
		case i == active:
			num, name = chipStyle, chipStyle
		case locked:
			name = faintStyle
		}
		strip += num.Render(fmt.Sprintf(" %d ", i+1)) + name.Render(t.label+" ")
	}
	for _, left := range []string{brand + release, brand} {
		if lipgloss.Width(left)+1+lipgloss.Width(strip) <= width {
			return ends(left, strip, width) + "\n" + hrule(width)
		}
	}
	return strip + "\n" + hrule(width)
}

// ── Counter badges (warnings / infos / errors during a build) ────────────────
// Rendered as small pills; zero-valued counters render faint so the eye only
// catches the ones that lit up.
func badge(glyph string, n int, on lipgloss.Color) string {
	st := faintStyle
	if n > 0 {
		st = lipgloss.NewStyle().Foreground(on).Bold(true)
	}
	return st.Render(fmt.Sprintf("%s %d", glyph, n))
}

// counterBar shows how many notes, warnings and errors a build has printed.
func counterBar(c counters) string {
	return strings.Join([]string{
		badge("ℹ", c.info, cInfo),
		badge("⚠", c.warn, cWarn),
		badge("✗", c.errs, cFail),
	}, "  ")
}

// ── small helpers ────────────────────────────────────────────────────────────

func maxInt(a, b int) int {
	if a > b {
		return a
	}
	return b
}

func minInt(a, b int) int {
	if a < b {
		return a
	}
	return b
}

// keyHint renders a key and what it does, for the bottom of the screen.
func keyHint(key, action string) string {
	return keyCapStyle.Render(key) + " " + dimStyle.Render(action)
}

// helpBar joins key hints with plain spacing (no separator dots), on as many
// lines as the width asks for.
func helpBar(width int, pairs ...[2]string) string {
	const gap = "   "
	var b strings.Builder
	col := 0
	for _, p := range pairs {
		hint := keyHint(p[0], p[1])
		w := lipgloss.Width(hint)
		switch {
		case col == 0:
		case col+len(gap)+w > width:
			b.WriteByte('\n')
			col = 0
		default:
			b.WriteString(gap)
			col += len(gap)
		}
		b.WriteString(hint)
		col += w
	}
	return b.String()
}

// progressBar renders a thin done/total bar of the given width.
func progressBar(done, total, width int) string {
	if total <= 0 || width <= 0 {
		return ""
	}
	filled := int(float64(done) / float64(total) * float64(width))
	filled = clampInt(filled, 0, width)
	bar := lipgloss.NewStyle().Foreground(cOK).Render(strings.Repeat("━", filled)) +
		lipgloss.NewStyle().Foreground(cBorder).Render(strings.Repeat("━", width-filled))
	return bar
}
