// Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
// All rights reserved.
// Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

// The selector: the grid of the targets, what is selected and its keys.

package main

import (
	"strings"

	tea "github.com/charmbracelet/bubbletea"
)

// selCol is one column of the select grid: a section header + the target
// indices (into m.targets) under it.
type selColumn struct {
	group string
	items []int
}

// osGroups are the OS sections, in the order of the grid.
var osGroups = []string{"macOS", "iOS", "tvOS", "Windows", "Linux", "Android", "Web", "Tizen", "webOS", "OHOS"}

// columns is how many OS sections stand side by side: three in 80 columns, two
// in a narrower terminal, up to five in a wide one.
func (m model) columns() int {
	return clampInt((m.width-2+gridGap)/(gridRowW+gridGap), 1, 5)
}

// selBands lays the OS sections out as bands of m.columns() columns, then the
// band of the Tools.
func (m model) selBands() [][]selColumn {
	col := func(g string) selColumn {
		var idx []int
		for i, t := range m.targets {
			if t.Group == g {
				idx = append(idx, i)
			}
		}
		return selColumn{g, idx}
	}
	var bands [][]selColumn
	for i, g := range osGroups {
		if i%m.columns() == 0 {
			bands = append(bands, nil)
		}
		last := len(bands) - 1
		bands[last] = append(bands[last], col(g))
	}
	return append(bands, []selColumn{col("Tools")})
}

// compileBands is the number of OS bands of selBands; the Tools band
// follows them.
func (m model) compileBands() int {
	return (len(osGroups) + m.columns() - 1) / m.columns()
}

// resize takes the size of the terminal. The grid depends on the width, so the
// cursor is put back on its target.
func (m *model) resize(w, h int) {
	idx, ok := m.focusedIdx(m.selBands())
	m.width, m.height = w, h
	if ok {
		m.focusTarget(idx)
	} else {
		m.clampGridCursor(m.selBands())
	}
	*m = m.clampSetScroll(m.settingsListHeight())
	if m.screen == scLog && m.logFollow {
		m.logScroll = m.maxScroll(m.run[m.logIdx])
	}
}

// focusedIdx returns the target index under the cursor (false if on Build).
func (m model) focusedIdx(bands [][]selColumn) (int, bool) {
	if m.onBuild || m.selBand >= len(bands) {
		return 0, false
	}
	band := bands[m.selBand]
	if m.selCol >= len(band) {
		return 0, false
	}
	col := band[m.selCol]
	if m.selRow >= len(col.items) {
		return 0, false
	}
	return col.items[m.selRow], true
}

// focusTarget puts the grid cursor on the target of index want.
func (m *model) focusTarget(want int) {
	for bi, band := range m.selBands() {
		for ci, c := range band {
			for ri, idx := range c.items {
				if idx == want {
					m.selBand, m.selCol, m.selRow = bi, ci, ri
				}
			}
		}
	}
}

// ── Hierarchical selection (group "all" + the global "All binaries") ─────────
//
// A group's "all" cell (macOS all, Windows all, …) covers that group's per-arch
// cells; "All binaries" covers every cell. A covered cell shows checked but
// dimmed and can't be toggled — selecting the parent already includes it.

// groupAllIndex returns the index of a group's "all" target, or -1.
func (m model) groupAllIndex(group string) int {
	for i, t := range m.targets {
		if t.Group == group && strings.HasPrefix(t.Label, "all") {
			return i
		}
	}
	return -1
}

// cellCovered reports whether a cell is implied by a higher-level selection
// (the global "All binaries", or its group's "all").
func (m model) cellCovered(idx int) bool {
	if m.allBinaries {
		// "All binaries" covers only the binary builds — the Publish steps
		// (Manifest, Verify) stay independently selectable.
		return m.targets[idx].Group != "Tools"
	}
	t := m.targets[idx]
	ga := m.groupAllIndex(t.Group)
	return ga >= 0 && ga != idx && m.selected[ga]
}

// cellChecked reports whether a cell should render as selected.
func (m model) cellChecked(idx int) bool { return m.selected[idx] || m.cellCovered(idx) }

// focusedUnavailReason returns a "Label — why" hint when the grid cursor is on
// an unavailable target, else "".
func (m model) focusedUnavailReason() string {
	if m.onTabs || m.onBuildTabs || m.onAllBin || m.onBuild || m.onSkip || m.onCleanWork || m.buildTab == 2 {
		return ""
	}
	idx, ok := m.focusedIdx(m.selBands())
	if !ok {
		return ""
	}
	t := m.targets[idx]
	if r := t.unavailReason(); r != "" {
		return t.fullLabel() + " — " + r
	}
	return ""
}

// selectedCount counts the checked binary cells, EXCLUDING the per-group "all"
// rows (those are aggregate controls, not binaries — counting them on top of
// their covered arches would double-count).
func (m model) selectedCount() int {
	n := 0
	for i, t := range m.targets {
		if m.isAction(i) { // Manifest / Verify run on their own
			continue
		}
		if m.cellChecked(i) && t.Available() && m.groupAllIndex(t.Group) != i {
			n++
		}
	}
	return n
}

// cellLocked reports whether a cell can't be toggled (because it's covered).
func (m model) cellLocked(idx int) bool { return m.cellCovered(idx) }

// allBinaryKeys resolves "All binaries" to the minimal build set: each OS
// group's "all", filtered by availability. The Publish steps (Manifest,
// Verify) are NOT included — they stay opt-in.
func (m model) allBinaryKeys() []string {
	var keys []string
	seen := map[string]bool{}
	for _, t := range m.targets {
		if !t.Available() || t.Group == "Tools" {
			continue
		}
		if ga := m.groupAllIndex(t.Group); ga >= 0 && !seen[t.Group] {
			seen[t.Group] = true
			keys = append(keys, m.targets[ga].Key)
		}
	}
	return keys
}

// buildTabLabels are the build-page sub-tabs.
var buildTabLabels = []string{"Compile", "Tools", "Docker"}

// tabBandRange returns the [lo, hi) band indices shown by the active build tab:
// Compile = the OS bands; Tools = the actions band.
func (m model) tabBandRange() (int, int) {
	if m.buildTab == 1 {
		return m.compileBands(), m.compileBands() + 1 // Tools
	}
	return 0, m.compileBands() // Compile
}

func (m *model) firstGridCell() {
	lo, _ := m.tabBandRange()
	m.selBand, m.selCol, m.selRow = lo, 0, 0
}

func (m *model) lastGridCell(bands [][]selColumn) {
	_, hi := m.tabBandRange()
	m.selBand = clampInt(hi-1, 0, len(bands)-1)
	m.selCol = clampInt(m.selCol, 0, len(bands[m.selBand])-1)
	m.selRow = len(bands[m.selBand][m.selCol].items) - 1
}

func (m model) keySelect(k string) (tea.Model, tea.Cmd) {
	if m.onTabs {
		return m.keyHeaderTabs(k)
	}
	if m.onBuildTabs {
		return m.keyBuildTabs(k)
	}
	if m.buildTab == 2 { // Docker management tab — its own list cursor
		return m.keyDocker(k)
	}
	if m.onAllBin {
		return m.keyAllBin(k)
	}
	bands := m.selBands()
	switch k {
	case "q", "esc":
		return m, tea.Quit
	case "a":
		m.toggleAllBinaries()
	case "up", "k":
		m.navUp(bands)
	case "down", "j":
		m.navDown(bands)
	case "left", "h":
		m.navLeft(bands)
	case "right", "l":
		m.navRight(bands)
	case " ", "enter":
		// Activate the focused element: toggle a target, run an action
		// (Manifest / Update CA / Verify), flip the skip option, or start the build.
		switch {
		case m.onBuild:
			m.begin()
		case m.onSkip:
			m.toggleSkip()
		case m.onCleanWork:
			m.toggleCleanWork()
		default:
			m.activateFocused(bands)
		}
	}
	return m, nil
}

// toggleAllBinaries flips the global "All binaries" selection. Turning it on
// clears the per-target frontier (everything becomes covered anyway).
func (m *model) toggleAllBinaries() {
	m.allBinaries = !m.allBinaries
	if m.allBinaries {
		m.selected = map[int]bool{}
	}
}

// toggleSkip flips the "skip remaining builds on failure" option (in the Tools
// section) and persists it immediately.
func (m *model) toggleSkip() {
	m.settings.SkipOnFailure = !m.settings.SkipOnFailure
	if m.ctx != nil {
		_ = m.settings.save(m.ctx.scriptsRoot)
	}
}

// toggleCleanWork flips the "delete each OS's work tree after it builds" option
// (in the Tools section) and persists it immediately.
func (m *model) toggleCleanWork() {
	m.settings.CleanWorkAfterBuild = !m.settings.CleanWorkAfterBuild
	if m.ctx != nil {
		_ = m.settings.save(m.ctx.scriptsRoot)
	}
}

// isAction reports whether a cell is a one-shot action (Publish steps:
// Manifest / Verify) that runs immediately rather than being toggled.
func (m model) isAction(idx int) bool { return m.targets[idx].Group == "Tools" }

// activateFocused acts on the grid cell under the cursor: run it immediately if
// it's an action (Manifest / Verify), otherwise toggle it (honouring coverage
// locks; turning a group "all" on clears its now-covered per-arch selections).
func (m *model) activateFocused(bands [][]selColumn) {
	idx, ok := m.focusedIdx(bands)
	if !ok || !m.targets[idx].Available() || m.cellLocked(idx) {
		return
	}
	t := m.targets[idx]
	if m.isAction(idx) { // Manifest / Verify → run now, each on its own screen
		switch t.Key {
		case "verify":
			m.startVerify()
		case "update-cacert":
			m.startUpdateCacert()
		default:
			m.startRun([]string{t.Key})
		}
		return
	}
	now := !m.selected[idx]
	m.selected[idx] = now
	if !now {
		delete(m.selected, idx)
		return
	}
	if m.groupAllIndex(t.Group) == idx { // a group "all" → drop covered arches
		for j, tj := range m.targets {
			if tj.Group == t.Group && j != idx {
				delete(m.selected, j)
			}
		}
	}
}

// keyAllBin handles the cursor while it's on the "All binaries" control
// (Compile tab).
func (m model) keyAllBin(k string) (tea.Model, tea.Cmd) {
	switch k {
	case "q", "esc":
		return m, tea.Quit
	case " ", "a":
		m.toggleAllBinaries()
	case "up", "k":
		m.onAllBin = false
		m.onBuildTabs = true // up → Compile/Tools strip
	case "down", "j":
		m.onAllBin = false
		m.firstGridCell()
	}
	return m, nil
}

// keyBuildTabs handles the cursor on the Compile/Tools sub-tab strip.
func (m model) keyBuildTabs(k string) (tea.Model, tea.Cmd) {
	switch k {
	case "q":
		return m, tea.Quit
	case "left", "h":
		if m.buildTab > 0 {
			m.buildTab--
		}
	case "right", "l":
		if m.buildTab < len(buildTabLabels)-1 {
			m.buildTab++
		}
		if m.buildTab == 2 { // hovering Docker → prefetch image status (async)
			m.startDockerRefresh()
		}
	case "up", "k":
		return m.enterHeaderTabs(), nil
	case "down", "j", "enter", " ", "esc":
		m.onBuildTabs = false
		switch m.buildTab {
		case 0: // Compile → land on All binaries
			m.onAllBin = true
		case 1: // Tools → the build options sit at the top
			m.onSkip = true
		case 2: // Docker → the image-management list
			m.dockerCursor = 0     // cursor visible immediately (no wait)
			m.startDockerRefresh() // status fills in from the background query
		}
	}
	return m, nil
}

// ── Top tab strip (Build/Settings/Dependencies) — a focus zone above every
// section's content. Reached by pressing ↑ at the top of the content on the
// Build, Settings and Dependencies screens; there is a single cursor, so when
// the strip is focused the content shows no selection. ──────────────────────
