// Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
// All rights reserved.
// Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

package main

import (
	"strings"

	tea "github.com/charmbracelet/bubbletea"
	"github.com/charmbracelet/lipgloss"
)

// The Update-CA-bundle screen runs scripts/update_cacert.sh, streaming its
// output live (so the download is visibly happening), then renders a card with
// the refreshed bundle's provenance — Mozilla date, root count, size, path —
// plus a reminder that the bytes only ship after a binary rebuild.

// ucLineMsg is one line streamed from the refresh script.
type ucLineMsg struct{ line string }

// ucDoneMsg is sent once, after the last line, when the script exits.
type ucDoneMsg struct{ err error }

// startUpdateCacert switches to the screen and runs the refresh in a goroutine,
// streaming ucLineMsg per line and a final ucDoneMsg (picked up by the model's
// standing listen() on m.sub).
func (m *model) startUpdateCacert() {
	m.screen = scUpdateCacert
	m.ucRunning = true
	m.ucLog = nil
	m.ucErr = nil
	m.ucResult = cacertResult{}
	m.ucScroll = 0
	sub := m.sub
	ctx := m.ctx
	go func() {
		err := runUpdateCacert(ctx, func(l string) { sub <- ucLineMsg{line: l} })
		sub <- ucDoneMsg{err: err}
	}()
}

// ucViewHeight is the room of the output, under the result when there is one.
func (m model) ucViewHeight() int {
	return maxInt(1, m.room(m.head(m.ucTitle()), m.foot("", ""))-lipgloss.Height(m.ucResultView()))
}

func (m model) keyUpdateCacert(k string) (tea.Model, tea.Cmd) {
	page := m.ucViewHeight()
	maxScroll := maxInt(0, len(m.ucLog)-page)
	switch k {
	case "esc":
		if !m.ucRunning {
			return m.leaveTo(scTools)
		}
	case "up", "k":
		if m.ucScroll > 0 {
			m.ucScroll--
		}
	case "down", "j":
		if m.ucScroll < maxScroll {
			m.ucScroll++
		}
	case "pgup":
		m.ucScroll = maxInt(0, m.ucScroll-page)
	case "pgdown", " ":
		m.ucScroll = clampInt(m.ucScroll+page, 0, maxScroll)
	case "home", "g":
		m.ucScroll = 0
	case "end", "G":
		m.ucScroll = maxScroll
	}
	return m, nil
}

// ucCard renders the bordered provenance panel shown once the refresh succeeds.
func (m model) ucCard() string {
	r := m.ucResult
	val := func(s string) string {
		if s == "" {
			return "—"
		}
		return s
	}
	certs := "—"
	if r.count != "" {
		certs = r.count + " roots"
	}
	row := func(label, v string) string {
		return faintStyle.Render(padTrunc(label, 14)) + textStyle.Render(v)
	}
	// The dest is an absolute path — bound it to the viewport so a long
	// checkout path can't widen the card past the terminal and wrap (which
	// shatters the rounded border). It's also shown in full in the log above.
	destW := maxInt(12, m.w()-24)
	inner := strings.Join([]string{
		okStyle.Render("✓ ") + textStyle.Render("Mozilla CA bundle updated"),
		"",
		row("Source", "curl.se → Mozilla"),
		row("Published", val(r.date)),
		row("Certificates", certs),
		row("Size", val(r.size)),
		row("File", truncate(val(r.dest), destW)),
	}, "\n")
	return lipgloss.NewStyle().
		Border(lipgloss.RoundedBorder()).
		BorderForeground(cBorder).
		Padding(0, 2).
		Render(inner)
}

func (m model) ucTitle() string {
	switch {
	case m.ucRunning:
		return heading("CA CERTIFICATES", "") + accentStyle.Render("   "+spinnerFrames[m.spinPos]+" downloading the bundle of Mozilla from curl.se")
	case m.ucErr != nil:
		return heading("CA CERTIFICATES", "") + failStyle.Render("   ✗ failed")
	}
	return heading("CA CERTIFICATES", "") + okStyle.Render("   ✓ updated")
}

// ucResultView is what stands over the output once the script has ended.
func (m model) ucResultView() string {
	switch {
	case m.ucRunning:
		return ""
	case m.ucErr != nil:
		return warnStyle.Render(m.ucErr.Error()) + "\n"
	}
	return m.ucCard() + "\n"
}

func (m model) viewUpdateCacert() string {
	left := ""
	if !m.ucRunning && m.ucErr == nil {
		left = dimStyle.Render("The next build has the new certificates in it")
	}
	return m.layout(m.head(m.ucTitle()), func(w int) string {
		lines := make([]string, len(m.ucLog))
		for i, l := range m.ucLog {
			lines[i] = logLine(l, w-2, false)
		}
		h := m.ucViewHeight()
		return m.ucResultView() + "\n" + scrollView(lines, h, clampInt(m.ucScroll, 0, maxInt(0, len(lines)-h)), w)
	}, m.foot(left, ""), 0)
}
