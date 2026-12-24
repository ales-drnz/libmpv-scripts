// Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
// All rights reserved.
// Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

// Moving between the screens, the tab strips and the cells of a grid.

package main

import (
	tea "github.com/charmbracelet/bubbletea"
)

// gotoSettings switches to the Settings screen, seeding the staged edit state
// from the persisted settings.
func (m model) gotoSettings() model {
	m.setEnabled = m.settings.enabledSet()
	m.setNotice = ""
	m.confirmPending = false
	m.onSetTabs = false
	m.screen = scSettings
	m.rebuildSetRows()
	m.setCur = m.firstSelectableRow()
	m.setScroll = 0
	return m
}

// requestLeaveSettings either opens the unsaved-changes dialog (when there are
// staged edits) or navigates straight to dest. It is only meaningful from the
// Settings screen; from elsewhere it just navigates.
func (m model) requestLeaveSettings(dest screen) (tea.Model, tea.Cmd) {
	if m.screen == scSettings && m.isDirty() {
		m.confirmPending = true
		m.confirmDest = dest
		m.confirmCur = 0
		return m, nil
	}
	return m.navTo(dest), nil
}

// navTo switches to a top screen, running any per-screen entry logic.
func (m model) navTo(dest screen) model {
	switch dest {
	case scSettings:
		return m.gotoSettings()
	case scDeps:
		return m.gotoDeps()
	default:
		m.screen = scSelect
		m.onTabs = false
		return m
	}
}

// gotoDeps switches to the Dependencies screen, parsing live versions once.
func (m model) gotoDeps() model {
	if m.depVers == nil && m.ctx != nil {
		m.depVers = readPinnedVersions(m.ctx.scriptsRoot)
	}
	m.screen = scDeps
	m.onTabs = false
	m.depScroll = 0
	return m
}

// sectionIndex maps a screen to its tab index in the strip.
func sectionIndex(s screen) int {
	switch s {
	case scSettings:
		return 1
	case scDeps:
		return 2
	default:
		return 0
	}
}

// enterHeaderTabs moves the single cursor up into the top tab strip, starting
// on the current section's tab.
func (m model) enterHeaderTabs() model {
	m.onTabs = true
	m.onSetTabs = false
	m.onAllBin = false
	m.onBuildTabs = false
	m.tabCur = sectionIndex(m.screen)
	return m
}

// dropIntoContent moves the cursor from the strip back down into the current
// section's content (the level just below the header).
func (m model) dropIntoContent() model {
	m.onTabs = false
	switch m.screen {
	case scSelect:
		m.onBuildTabs = true // land on the Compile/Tools sub-tab strip
	case scSettings:
		m.onSetTabs = true // land on the sub-tab strip, one level down
	}
	return m
}

// switchSection navigates to the adjacent section (←→ on the header strip),
// keeping the cursor on the strip so you can keep moving — the same live-switch
// feel as the Decoders/Filters/Behavior sub-tabs. Leaving Settings with staged
// edits routes through the unsaved-changes dialog first.
func (m model) switchSection(dir int) (tea.Model, tea.Cmd) {
	next := sectionIndex(m.screen) + dir
	if next < 0 || next >= len(topTabs) {
		return m, nil // clamp at the ends
	}
	dest := scSelect
	switch next {
	case 1:
		dest = scSettings
	case 2:
		dest = scDeps
	}
	if m.screen == scSettings && m.isDirty() {
		return m.requestLeaveSettings(dest)
	}
	m = m.navTo(dest).enterHeaderTabs()
	return m, nil
}

// keyHeaderTabs handles navigation while the cursor is in the top tab strip,
// on any of the three top screens. ←→ switches section live; ↓/⏎ drops into
// the section's content.
func (m model) keyHeaderTabs(k string) (tea.Model, tea.Cmd) {
	switch k {
	case "left", "h":
		return m.switchSection(-1)
	case "right", "l":
		return m.switchSection(1)
	case "down", "j", "enter", " ", "esc", "q":
		return m.dropIntoContent(), nil
	}
	return m, nil
}

func (m *model) navUp(bands [][]selColumn) {
	lo, _ := m.tabBandRange()
	if m.onBuild { // Compile: Build button → grid (last row)
		m.onBuild = false
		m.lastGridCell(bands)
		return
	}
	// Tools options now sit ABOVE the actions grid: strip → Skip → Clean-work →
	// grid. So Clean-work → Skip → strip going up.
	if m.onCleanWork {
		m.onCleanWork = false
		m.onSkip = true
		return
	}
	if m.onSkip {
		m.onSkip = false
		m.onBuildTabs = true // Skip is the top of Tools → sub-tab strip
		return
	}
	if m.selRow > 0 {
		m.selRow--
		return
	}
	if m.selBand > lo { // top of column → previous band in this tab
		m.selBand--
		m.selCol = clampInt(m.selCol, 0, len(bands[m.selBand])-1)
		m.selRow = len(bands[m.selBand][m.selCol].items) - 1
		return
	}
	// top of the active tab's grid
	if m.buildTab == 0 {
		m.onAllBin = true // Compile → All binaries
	} else {
		m.onCleanWork = true // Tools → the option row just above the grid
	}
}

func (m *model) navDown(bands [][]selColumn) {
	if m.onBuild {
		return
	}
	// Tools options sit ABOVE the grid: Skip → Clean-work → grid (top).
	if m.onSkip {
		m.onSkip = false
		m.onCleanWork = true
		return
	}
	if m.onCleanWork {
		m.onCleanWork = false
		m.firstGridCell()
		return
	}
	_, hi := m.tabBandRange()
	col := bands[m.selBand][m.selCol]
	if m.selRow < len(col.items)-1 {
		m.selRow++
		return
	}
	if m.selBand < hi-1 { // bottom → next band in this tab
		m.selBand++
		m.selCol = clampInt(m.selCol, 0, len(bands[m.selBand])-1)
		m.selRow = 0
		return
	}
	// bottom of the grid
	if m.buildTab == 0 {
		m.onBuild = true // Compile → Build button
	}
	// Tools: the grid is the bottom — nothing below it now.
}

func (m *model) navLeft(bands [][]selColumn) {
	if m.onBuild || m.onSkip || m.onCleanWork || m.selCol == 0 {
		return
	}
	m.selCol--
	m.selRow = clampInt(m.selRow, 0, len(bands[m.selBand][m.selCol].items)-1)
}

func (m *model) navRight(bands [][]selColumn) {
	if m.onBuild || m.onSkip || m.onCleanWork || m.selCol >= len(bands[m.selBand])-1 {
		return
	}
	m.selCol++
	m.selRow = clampInt(m.selRow, 0, len(bands[m.selBand][m.selCol].items)-1)
}

// gridUp / gridDown move the cursor within the grid only (no header / Build
// button transitions) — used by the build screen.
// clampGridCursor keeps (selBand, selCol, selRow) inside the given bands. The
// dashboard shows fewer bands than the selector, so a cursor left on a band that
// doesn't exist here (e.g. Tools, after launching Verify) would index out of
// range; clamping makes the grid nav panic-proof.
func (m *model) clampGridCursor(bands [][]selColumn) {
	if len(bands) == 0 {
		return
	}
	m.selBand = clampInt(m.selBand, 0, len(bands)-1)
	m.selCol = clampInt(m.selCol, 0, len(bands[m.selBand])-1)
	m.selRow = clampInt(m.selRow, 0, maxInt(0, len(bands[m.selBand][m.selCol].items)-1))
}

func (m *model) gridUp(bands [][]selColumn) {
	m.clampGridCursor(bands)
	if m.selRow > 0 {
		m.selRow--
		return
	}
	if m.selBand > 0 {
		m.selBand--
		m.selCol = clampInt(m.selCol, 0, len(bands[m.selBand])-1)
		m.selRow = len(bands[m.selBand][m.selCol].items) - 1
	}
}

func (m *model) gridDown(bands [][]selColumn) {
	m.clampGridCursor(bands)
	col := bands[m.selBand][m.selCol]
	if m.selRow < len(col.items)-1 {
		m.selRow++
		return
	}
	if m.selBand < len(bands)-1 {
		m.selBand++
		m.selCol = clampInt(m.selCol, 0, len(bands[m.selBand])-1)
		m.selRow = 0
	}
}
