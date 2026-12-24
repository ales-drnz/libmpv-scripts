// Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
// All rights reserved.
// Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

// The log of a build, live or finished.

package main

import (
	"fmt"
	"strings"

	tea "github.com/charmbracelet/bubbletea"
	"github.com/charmbracelet/lipgloss"
)

func (m model) keyLog(k string) (tea.Model, tea.Cmd) {
	it := m.run[m.logIdx]
	page := m.logViewHeight()
	switch k {
	case "esc", "left", "h", "q":
		m.screen = m.logReturn
	case "up", "k":
		if m.logScroll > 0 {
			m.logScroll--
		}
		m.logFollow = false
	case "down", "j":
		if m.logScroll < m.maxScroll(it) {
			m.logScroll++
		}
		m.logFollow = m.logScroll >= m.maxScroll(it)
	case "pgup":
		m.logScroll -= page
		if m.logScroll < 0 {
			m.logScroll = 0
		}
		m.logFollow = false
	case "pgdown", " ":
		m.logScroll += page
		if m.logScroll > m.maxScroll(it) {
			m.logScroll = m.maxScroll(it)
		}
		m.logFollow = m.logScroll >= m.maxScroll(it)
	case "home", "g":
		m.logScroll = 0
		m.logFollow = false
	case "end", "G":
		m.logScroll = m.maxScroll(it)
		m.logFollow = true
	}
	return m, nil
}

func (m model) viewLog() string {
	it := m.run[m.logIdx]
	lines := m.logLines(it)
	var title string
	if m.logFilter != "" {
		title = titleStyle.Render(vShortName(m.logFilter)) + dimStyle.Render("   verify log — this binary only")
	} else {
		glyph, gstyle := m.glyph(it)
		title = titleStyle.Render(it.t.fullLabel()) + "  " + gstyle.Render(glyph) +
			"  " + dimStyle.Render(m.timeCell(it))
	}

	h := m.logViewHeight()
	start := clampInt(m.logScroll, 0, maxInt(0, len(lines)-h))
	end := start + h
	if end > len(lines) {
		end = len(lines)
	}
	// Each row gets a one-column scrollbar gutter on the left (track + thumb when
	// the log overflows the panel), so the length of the session is visible at a
	// glance. Lines are truncated to the panel width minus that gutter.
	bar := scrollbar(len(lines), h, start)
	var body strings.Builder
	for i := 0; i < h; i++ {
		cell := " "
		if bar != nil {
			cell = bar[i]
		}
		line := ""
		if idx := start + i; idx < len(lines) {
			line = logStyle.Render(truncate(lines[idx], m.width-6))
		}
		writeParts(&body, cell, " ", line) // scrollbar + padding column
		if i < h-1 {
			body.WriteString("\n")
		}
	}

	panel := panelStyle.Width(m.width - 2).Render(body.String())
	pos := fmt.Sprintf("lines %d-%d/%d", start+1, end, len(lines))
	if m.logFollow {
		pos += "  following"
	}
	return m.layout(title, panel, dimStyle.Render(pos)+"\n"+m.logHelp(), 0)
}

func (m model) logHelp() string {
	return helpBar(m.width,
		[2]string{"↑↓/PgUp/PgDn", "scroll"},
		[2]string{"End", "follow"},
		[2]string{"Esc", "back"},
	)
}

func (m model) logViewHeight() int {
	// title, two borders, position line, the free line at the bottom
	return maxInt(3, m.height-5-lipgloss.Height(m.logHelp()))
}

func (m model) maxScroll(it *item) int {
	max := len(m.logLines(it)) - m.logViewHeight()
	if max < 0 {
		return 0
	}
	return max
}

// logLines returns the lines of it.log to show. When logFilter is set (the
// verify report scoped Enter to one binary), only that binary's section of the
// verifier output is returned — from its "════ <name>" header up to the next
// section header — so you read just that platform, not the whole run.
func (m model) logLines(it *item) []string {
	if m.logFilter == "" {
		return it.log
	}
	start := -1
	for i, ln := range it.log {
		if strings.Contains(ln, "════") && strings.Contains(ln, m.logFilter) {
			start = i
			break
		}
	}
	if start < 0 {
		return it.log // section not emitted yet → show the whole log
	}
	end := len(it.log)
	for i := start + 1; i < len(it.log); i++ {
		if strings.Contains(it.log[i], "════") {
			end = i
			break
		}
	}
	return it.log[start:end]
}

// openLog switches to the log screen for run item ri, optionally scoped to one
// binary's section (filter), and remembers ret to return to on exit.
func (m *model) openLog(ri int, filter string, ret screen) {
	if ri < 0 || ri >= len(m.run) {
		return
	}
	m.screen = scLog
	m.logReturn = ret
	m.logFilter = filter
	m.logIdx = ri
	m.logFollow = true
	m.logScroll = m.maxScroll(m.run[ri])
}
