// Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
// All rights reserved.
// Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

// The Tools tab: the options of a build, and what is done with its libraries.

package main

import (
	"strings"

	tea "github.com/charmbracelet/bubbletea"
)

// toolRow is one row of the tab: an option when on is set, or else an action.
type toolRow struct {
	label, desc string
	on          func(m *model) *bool
	target      int // of an action, into m.targets
}

func (m model) toolRows() []toolRow {
	rows := []toolRow{
		{label: "Stop at a failure", desc: "skip the builds left when one fails", on: func(m *model) *bool { return &m.settings.SkipOnFailure }},
		{label: "Clean after a build", desc: "delete its work folder once a platform is built", on: func(m *model) *bool { return &m.settings.CleanWorkAfterBuild }},
	}
	for i, t := range m.targets {
		if t.Group == "Tools" {
			rows = append(rows, toolRow{label: t.Label, desc: t.Desc, target: i})
		}
	}
	return rows
}

// flip turns an option of the settings and saves it at once.
func (m *model) flip(v *bool) {
	*v = !*v
	if m.ctx != nil {
		_ = m.settings.save(m.ctx.scriptsRoot)
	}
}

func (m model) keyTools(k string) (tea.Model, tea.Cmd) {
	rows := m.toolRows()
	switch k {
	case "up", "k":
		m.toolCur = maxInt(0, m.toolCur-1)
	case "down", "j":
		m.toolCur = clampInt(m.toolCur+1, 0, len(rows)-1)
	case "esc":
		return m.leaveTo(scSelect)
	case " ", "enter":
		r := rows[m.toolCur]
		if r.on != nil {
			m.flip(r.on(&m))
			return m, nil
		}
		t := m.targets[r.target]
		switch {
		case !t.Available():
			m.notice = t.Label + " " + t.unavailReason()
		case t.Key == "verify":
			m.startVerify()
		case t.Key == "update-cacert":
			m.startUpdateCacert()
		default:
			m.startRun([]string{t.Key})
		}
	}
	return m, nil
}

func (m model) viewTools() string {
	rows := m.toolRows()
	body := func(w int) string {
		var b strings.Builder
		for i, r := range rows {
			if i == 0 {
				writeLine(&b, heading("OPTIONS OF A BUILD", ""))
				writeLine(&b)
			} else if r.on == nil && rows[i-1].on != nil {
				writeLine(&b)
				writeLine(&b, heading("AFTER A BUILD", ""))
				writeLine(&b)
			}
			mark, ms, ls := "→", accentStyle, textStyle
			if r.on != nil {
				mark, ms = markOff, dimStyle
				if *r.on(&m) {
					mark, ms = markOn, okStyle
				}
			} else if !m.targets[r.target].Available() {
				mark, ms, ls = markNA, faintStyle, faintStyle
			}
			if i == m.toolCur {
				ls = brightStyle
			}
			writeLine(&b, line(w, i == m.toolCur, []seg{
				{mark + " ", ms}, {padTrunc(r.label, 21), ls}, {r.desc, dimStyle},
			}, seg{}))
		}
		return b.String()
	}
	button := pill("⏎ Run", cOK, true)
	if rows[m.toolCur].on != nil {
		button = pill("⏎ Switch", cAccent, true)
	}
	return m.layout(m.head(""), body, m.foot(warnStyle.Render(m.notice), button), -1)
}
