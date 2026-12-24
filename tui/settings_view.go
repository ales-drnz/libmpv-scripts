// Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
// All rights reserved.
// Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

package main

import (
	"fmt"
	"strings"

	tea "github.com/charmbracelet/bubbletea"
)

// setRow is one line in the settings list: either a non-selectable category
// header (header != "") or a toggleable entry. Entries whose name starts with
// "@" are behavior actions rather than ffmpeg catalog items.
type setRow struct {
	header    string
	name      string
	title     string
	desc      string
	appleOnly bool
	required  bool
	spacer    bool // blank visual gap (non-selectable)
}

func (r setRow) isHeader() bool { return r.header != "" }

// totalSettingsTabs counts the Settings sub-tabs (one per toggle section).
func totalSettingsTabs() int { return numToggleSections() }

// settingsTabLabels are the sub-tab labels: one per toggle section.
func settingsTabLabels() []string {
	out := make([]string, 0, numToggleSections())
	for _, s := range toggleSections() {
		out = append(out, s.Label)
	}
	return out
}

// rebuildSetRows flattens the active section into header + entry rows.
func (m *model) rebuildSetRows() {
	m.setRows = nil
	secs := toggleSections()
	if m.setTab < 0 || m.setTab >= len(secs) {
		return
	}
	sec := secs[m.setTab]
	// Master "All" toggle for the whole tab (on by default). Turning it off
	// clears the tab so you can pick items one at a time.
	m.setRows = append(m.setRows, setRow{
		name: "@all", title: "All",
		desc: "turn the whole section on or off",
	})
	// Group by category in first-seen order (robust to interleaving).
	var order []string
	groups := map[string][]toggle{}
	for _, it := range sec.items() {
		if _, ok := groups[it.Category]; !ok {
			order = append(order, it.Category)
		}
		groups[it.Category] = append(groups[it.Category], it)
	}
	for _, cat := range order {
		m.setRows = append(m.setRows, setRow{spacer: true}) // gap before each category
		m.setRows = append(m.setRows, setRow{header: cat})
		for _, it := range groups[cat] {
			m.setRows = append(m.setRows, setRow{
				name: nsKey(sec.Key, it.Name), title: it.Title, desc: it.Desc,
				appleOnly: it.AppleOnly, required: it.Required,
			})
		}
	}
}

// rowSelectable reports whether the cursor may land on row i. Headers and
// required (locked) entries are skipped — required items are shown opaque and
// are not interactive.
func (m model) rowSelectable(i int) bool {
	if i < 0 || i >= len(m.setRows) {
		return false
	}
	r := m.setRows[i]
	return !r.isHeader() && !r.spacer && !r.required
}

func (m model) firstSelectableRow() int {
	for i := range m.setRows {
		if m.rowSelectable(i) {
			return i
		}
	}
	return 0
}

// moveSetCur advances the cursor by dir (±1), skipping non-selectable rows.
func (m *model) moveSetCur(dir int) {
	i := m.setCur
	for {
		i += dir
		if i < 0 || i >= len(m.setRows) {
			return // out of range → leave cursor put
		}
		if m.rowSelectable(i) {
			m.setCur = i
			return
		}
	}
}

// countTab returns (on, total) toggleable items for a section tab. Returns
// (0,0) for the Behavior tab.
func (m model) countTab(tab int) (on, total int) {
	secs := toggleSections()
	if tab < 0 || tab >= len(secs) {
		return 0, 0
	}
	sec := secs[tab]
	for _, it := range sec.items() {
		total++
		if m.setEnabled[nsKey(sec.Key, it.Name)] {
			on++
		}
	}
	return
}

func (m *model) toggleAllInTab(on bool) {
	secs := toggleSections()
	if m.setTab >= len(secs) {
		return
	}
	sec := secs[m.setTab]
	for _, it := range sec.items() {
		key := nsKey(sec.Key, it.Name)
		if it.Required {
			m.setEnabled[key] = true
			continue
		}
		m.setEnabled[key] = on
	}
}

func (m *model) resetSelection() {
	m.setEnabled = defaultSettings().enabledSet()
	m.notice = "Every section is back to its defaults, not saved yet"
}

// isDirty reports whether the staged Settings edits differ from the persisted
// state. It is computed (not a sticky flag) so toggling something off and back
// to its original value clears the "unsaved" indicator.
func (m model) isDirty() bool {
	saved := m.settings.enabledSet()
	for k, v := range m.setEnabled {
		if saved[k] != v {
			return true
		}
	}
	return false
}

// persistSettings folds the staged edit state into the persisted settings and
// writes them (JSON + the ffmpeg override script). No-op without a build ctx.
// SkipOnFailure is owned by the build page, so settingsFromEnabled preserves it.
func (m *model) persistSettings() {
	m.settings = m.settings.settingsFromEnabled(m.setEnabled)
	if m.ctx != nil {
		_ = m.settings.save(m.ctx.scriptsRoot)
	}
}

// cycleTab switches the active sub-tab by dir, rebuilding the row list.
func (m *model) cycleTab(dir int) {
	n := totalSettingsTabs()
	m.setTab = (m.setTab + dir + n) % n
	m.rebuildSetRows()
	m.setCur = m.firstSelectableRow()
}

func (m model) keySettings(k string) (tea.Model, tea.Cmd) {
	switch k {
	case "esc":
		return m.leaveTo(scSelect)
	case "right", "l":
		m.cycleTab(1)
	case "left", "h":
		m.cycleTab(-1)
	case "up", "k":
		m.moveSetCur(-1)
	case "down", "j":
		m.moveSetCur(1)
	case "pgup":
		for i := 0; i < 8; i++ {
			m.moveSetCur(-1)
		}
	case "pgdown":
		for i := 0; i < 8; i++ {
			m.moveSetCur(1)
		}
	case "home", "g":
		m.setCur = m.firstSelectableRow()
	case "end", "G":
		for i := 0; i < len(m.setRows); i++ {
			m.moveSetCur(1)
		}
	case "a":
		m.toggleAllInTab(true)
	case "n":
		m.toggleAllInTab(false)
	case "r":
		m.resetSelection()
	case " ", "enter":
		m.toggleCurrent()
	}
	return m, nil
}

func (m *model) toggleCurrent() {
	if m.setCur < 0 || m.setCur >= len(m.setRows) {
		return
	}
	r := m.setRows[m.setCur]
	if r.isHeader() {
		return
	}
	switch r.name {
	case "@all":
		on, total := m.countTab(m.setTab)
		m.toggleAllInTab(on != total) // all on → turn off; otherwise → turn all on
	default:
		if r.required {
			// Required rows aren't selectable, so this is unreachable in
			// practice; keep the guard for safety.
			return
		}
		m.setEnabled[r.name] = !m.setEnabled[r.name]
	}
}

// ── render ───────────────────────────────────────────────────────────────────

func (m model) viewSettings() string {
	// The sections: the open one bright, with how much of it is on.
	var strip string
	for i, name := range settingsTabLabels() {
		on, total := m.countTab(i)
		ns, cs := dimStyle, faintStyle
		if i == m.setTab {
			ns, cs = titleStyle.Underline(true), accentStyle
		}
		strip += ns.Render(name) + cs.Render(fmt.Sprintf(" %d/%d", on, total)) + "   "
	}

	body := func(w int) string {
		var b strings.Builder
		for i, r := range m.setRows {
			switch {
			case r.spacer:
				writeLine(&b)
			case r.isHeader():
				writeLine(&b, "  "+hdrStyle.Render(r.header))
			default:
				writeLine(&b, m.settingRow(r, w, i == m.setCur))
			}
		}
		return b.String()
	}

	left, right := dimStyle.Render(m.setRows[m.setCur].desc), ""
	if m.notice != "" {
		left = warnStyle.Render(m.notice)
	}
	if m.isDirty() {
		right = warnStyle.Render("● not saved")
	}
	return m.layout(m.head(strings.TrimRight(strip, " ")), body, m.foot(left, right), -1)
}

// ── unsaved-changes dialog ───────────────────────────────────────────────────

var confirmButtons = []string{"Save", "Discard", "Keep editing"}

func (m model) keyConfirm(k string) (tea.Model, tea.Cmd) {
	switch k {
	case "left", "h":
		m.confirmCur = (m.confirmCur - 1 + len(confirmButtons)) % len(confirmButtons)
	case "right", "l", "tab":
		m.confirmCur = (m.confirmCur + 1) % len(confirmButtons)
	case "esc":
		m.confirmPending = false // esc = keep editing
	case "enter", " ":
		switch m.confirmCur {
		case 0: // Save
			m.persistSettings()
			m.confirmPending = false
			return m.navTo(m.confirmDest)
		case 1: // Discard — drop staged edits, revert to persisted state
			m.setEnabled = m.settings.enabledSet()
			m.confirmPending = false
			return m.navTo(m.confirmDest)
		case 2: // Keep editing
			m.confirmPending = false
		}
	}
	return m, nil
}

func (m model) viewConfirm() string {
	return m.dialog("Changes not saved", cWarn,
		textStyle.Render("You changed what goes into a build.")+"\n"+
			dimStyle.Render("Saving writes your own choices beside the defaults,\nwhich stay as they are: r brings them back."),
		confirmButtons, m.confirmCur,
		[2]string{"←→", "choose"}, [2]string{"⏎", "confirm"}, [2]string{"esc", "keep editing"})
}

func (m model) settingRow(r setRow, w int, cursor bool) string {
	mark, ms := markOff, dimStyle
	on := m.setEnabled[r.name]
	if r.name == "@all" {
		n, total := m.countTab(m.setTab)
		on = n == total
		if n > 0 && !on {
			mark, ms = markPart, warnStyle
		}
	}
	if on || r.required {
		mark, ms = markOn, okStyle
	}
	ns, note := textStyle, ""
	switch {
	case r.required:
		ms, ns, note = faintStyle, faintStyle, "always on"
	case cursor:
		ns = brightStyle
	case r.appleOnly:
		note = "Apple"
	}
	desc := truncate(r.desc, maxInt(1, w-32-len(note))) // the mark, the title and the note
	return line(w, cursor, []seg{{mark + " ", ms}, {padTrunc(r.title, 24) + " ", ns}, {desc, dimStyle}}, seg{note, faintStyle})
}
