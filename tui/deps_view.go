// Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
// All rights reserved.
// Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

package main

import (
	"fmt"
	"strings"

	tea "github.com/charmbracelet/bubbletea"
	"github.com/charmbracelet/lipgloss"
)

func (m model) keyDeps(k string) (tea.Model, tea.Cmd) {
	page := m.room(m.depsHead(), m.foot("", ""))
	last := maxInt(0, len(m.depLines(m.w()))-page)
	switch k {
	case "esc":
		return m.leaveTo(scSelect)
	case "up", "k":
		m.depScroll--
	case "down", "j":
		m.depScroll++
	case "pgup":
		m.depScroll -= page
	case "pgdown", " ":
		m.depScroll += page
	case "home", "g":
		m.depScroll = 0
	case "end", "G":
		m.depScroll = last
	}
	m.depScroll = clampInt(m.depScroll, 0, last)
	return m, nil
}

// depVersion resolves the version to display: the live pin from _versions.sh
// when available, else the catalog fallback.
func (m model) depVersion(d Dep) string {
	if d.EnvVar == "" {
		return d.Version // per-platform
	}
	if v, ok := m.depVers[d.EnvVar]; ok && v != "" {
		return v
	}
	return d.Version
}

// depLines is the whole list, for w columns.
func (m model) depLines(w int) []string {
	var lines []string
	nameW, verW := 12, 12
	for _, d := range dependencyCatalog() {
		if l := len(d.Name); l > nameW {
			nameW = l
		}
	}
	lastCat := ""
	purposeW := w - nameW - verW - 23 // the license and the gaps
	if purposeW < 12 {
		purposeW = 12
	}
	for _, d := range dependencyCatalog() {
		if d.Category != lastCat {
			if lastCat != "" {
				lines = append(lines, "")
			}
			lines = append(lines, hdrStyle.Render(d.Category))
			lastCat = d.Category
		}
		ver := m.depVersion(d)
		verCell := lipgloss.NewStyle().Foreground(cAccent).Render(padTrunc(ver, verW))
		name := textStyle.Render(padTrunc(d.Name, nameW))
		lic := faintStyle.Render(padTrunc(d.License, 14))
		purpose := dimStyle.Render(truncate(d.Purpose, purposeW))
		lines = append(lines, fmt.Sprintf("  %s  %s  %s  %s", name, verCell, lic, purpose))
	}
	return lines
}

func (m model) depsHead() string {
	return m.head(heading("DEPENDENCIES", fmt.Sprintf("%d, with the version each build pins", len(dependencyCatalog()))))
}

func (m model) viewDeps() string {
	return m.layout(m.depsHead(), func(w int) string {
		return strings.Join(m.depLines(w), "\n")
	}, m.foot(dimStyle.Render("The versions are in scripts/shared/_versions.sh"), ""), m.depScroll)
}
