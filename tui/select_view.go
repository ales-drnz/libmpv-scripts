// Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
// All rights reserved.
// Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

// How the Build tab is drawn.

package main

import (
	"fmt"
	"strings"

	"github.com/charmbracelet/lipgloss"
)

func (m model) viewSelect() string {
	picked, _ := m.selection()
	body := func(w int) string {
		var b strings.Builder
		ps := m.platforms()
		cur, _ := m.place(ps)
		writeLine(&b, heading("PLATFORMS", fmt.Sprintf("%d of %d selected", len(picked), len(m.buildable()))))
		writeLine(&b)
		for r, p := range ps {
			if !p.ok && (r == 0 || ps[r-1].ok) {
				writeLine(&b)
				writeLine(&b, heading("NOT ON THIS COMPUTER", ""))
				writeLine(&b)
			}
			writeLine(&b, m.platformRow(p, w, r == cur))
		}
		return b.String()
	}

	var left string
	button := pill("⏎ Build", cFaint, false)
	switch t := m.targets[m.cur]; {
	case m.notice != "":
		left = warnStyle.Render(m.notice)
	case !t.Available():
		left = warnStyle.Render(t.fullLabel() + " " + t.unavailReason())
	case len(picked) == 0:
		left = dimStyle.Render("Nothing selected")
	}
	if len(picked) > 0 {
		button = pill(fmt.Sprintf("⏎ Build %d", len(picked)), cOK, true)
		if left == "" {
			left = textStyle.Render(m.pickedNames(picked, m.w()-lipgloss.Width(button)-2))
		}
	}
	return m.layout(m.head(""), body, m.foot(left, button), -1)
}

// pickedNames lists the selected targets, as many as w columns hold.
func (m model) pickedNames(picked []int, w int) string {
	names := make([]string, len(picked))
	for i, idx := range picked {
		names[i] = m.targets[idx].fullLabel()
	}
	for n := len(names); n > 0; n-- {
		s := strings.Join(names[:n], ", ")
		if n < len(names) {
			s += fmt.Sprintf(" and %d more", len(names)-n)
		}
		if lipgloss.Width(s) <= w {
			return s
		}
	}
	return fmt.Sprintf("%d targets", len(names))
}

// platformRow is a platform with its architectures side by side, and what it
// is built with. The one under the cursor is filled.
func (m model) platformRow(p platform, w int, cursor bool) string {
	name := hdrStyle
	switch {
	case !p.ok:
		name = faintStyle
	case cursor:
		name = brightStyle
	}
	left := []seg{{padTrunc(p.group, 9), name}}
	for _, i := range p.archs {
		t := m.targets[i]
		mark, ms, ls := markOff, dimStyle, textStyle
		switch {
		case !t.Available():
			mark, ms, ls = markNA, faintStyle, faintStyle
		case m.selected[i]:
			mark, ms, ls = markOn, okStyle, brightStyle.Bold(false)
		}
		if cursor && i == m.cur {
			ms, ls = chipStyle, chipStyle
		}
		left = append(left, seg{" " + mark + " ", ms}, seg{t.Label + " ", ls}, seg{" ", textStyle})
	}
	note := dimStyle
	if !p.ok {
		note = faintStyle
	}
	return line(w, cursor, left, seg{m.platformNote(p), note})
}

// platformNote says what a platform is built with, or why it is not here.
func (m model) platformNote(p platform) string {
	t := m.targets[p.archs[0]]
	switch {
	case t.AppleOnly && !p.ok:
		return "needs a Mac"
	case !p.ok:
		return "needs macOS or Linux"
	case t.AppleOnly:
		return "Xcode"
	case t.nativeOnDarwin && hostOS == "darwin" && !m.settings.ForceAndroidDocker:
		return "NDK"
	case t.kind == kDocker:
		return "Docker"
	case m.emsdk:
		return "emsdk"
	}
	return "needs the emsdk"
}
