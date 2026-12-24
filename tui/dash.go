// Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
// All rights reserved.
// Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

// A run: its queue, its keys, and the state of the cells it fills.

package main

import (
	"time"

	tea "github.com/charmbracelet/bubbletea"
)

// begin builds the run queue from the current selection and starts it. No-op
// when nothing is selected. expand() resolves order, de-dups, and prepends
// the Docker image build when a Docker target needs it.
func (m *model) begin() {
	var keys []string
	if m.allBinaries {
		keys = m.allBinaryKeys()
	} else {
		for i, t := range m.targets {
			if m.selected[i] && t.Available() {
				keys = append(keys, t.Key)
			}
		}
	}
	if len(keys) == 0 {
		return
	}
	// Offer to wipe the cached work tree before a fresh build.
	if m.ctx != nil && hasWorkCache(m.ctx) {
		m.promptCleanThenBuild(keys)
		return
	}
	m.startRun(keys)
}

// startRun expands the given keys into a build queue and switches to the
// dashboard. Shared by the Build button and the one-shot action targets
// (Manifest / Verify).
func (m *model) startRun(keys []string) {
	if len(keys) == 0 {
		return
	}
	m.ctx.androidForceDocker = m.settings.ForceAndroidDocker // honor the Docker-tab toggle
	tg, err := m.ctx.expand(keys)
	if err != nil {
		return
	}
	m.run = nil
	for _, t := range tg {
		m.run = append(m.run, &item{t: t, status: stQueued})
	}
	m.queue = make([]int, len(m.run))
	for i := range m.run {
		m.queue[i] = i
	}
	m.skipNote = false
	m.screen = scDash
	m.onBuild = false
	m.onTabs = false
	m.onAllBin = false
	m.onSkip = false
	m.onCleanWork = false
	m.onBuildTabs = false
	m.focusFirstRunCell()
	m.startNext()
}

func (m model) keyDash(k string) (tea.Model, tea.Cmd) {
	bands := m.dashBands()
	m.clampGridCursor(bands) // selBand/selCol may be stale from another tab/screen
	if !m.buildActive() {
		m.onAbort = false // the Abort button only exists while building
	}
	switch k {
	case "q":
		m.killAll()
		return m, tea.Quit
	case "up", "k":
		if m.onAbort {
			m.onAbort = false // back up into the grid
		} else {
			m.gridUp(bands)
		}
	case "down", "j":
		// At the bottom of the grid, drop onto the Abort button (while building).
		col := bands[m.selBand][m.selCol]
		if !m.onAbort && m.buildActive() && m.selBand == len(bands)-1 && m.selRow >= len(col.items)-1 {
			m.onAbort = true
		} else {
			m.gridDown(bands)
		}
	case "left", "h":
		if !m.onAbort {
			m.navLeft(bands)
		}
	case "right", "l":
		if !m.onAbort {
			m.navRight(bands)
		}
	case "enter", " ":
		if m.onAbort {
			m.abortAll()
			return m, nil
		}
		if idx, ok := m.focusedIdx(bands); ok {
			if ri := m.primaryRunIndex(m.cellRunItems(idx)); ri >= 0 {
				m.openLog(ri, "", scDash)
			}
		}
	case "c":
		// Cancel all if the Abort button is focused, else just the focused build.
		if m.onAbort {
			m.abortAll()
			return m, nil
		}
		if idx, ok := m.focusedIdx(bands); ok {
			for _, it := range m.cellRunItems(idx) {
				if it.status == stBuilding {
					it.cancelled = true
					cancel(it)
				}
			}
		}
	case "b", "esc":
		if !m.buildActive() { // builds finished → back to the selector
			m.screen = scSelect
		}
	case "s":
		if !m.buildActive() {
			return m.gotoSettings(), nil
		}
	case "d":
		if !m.buildActive() {
			return m.gotoDeps(), nil
		}
	}
	return m, nil
}

// startNext launches the next queued build, sequentially. Returns nil when
// the queue is empty.
func (m *model) startNext() tea.Cmd {
	if m.running != -1 || len(m.queue) == 0 {
		return nil
	}
	idx := m.queue[0]
	m.queue = m.queue[1:]
	it := m.run[idx]
	it.status = stBuilding
	it.start = time.Now()
	m.running = idx
	it.cmd = start(it, m.ctx, m.sub)
	return nil
}

func (m *model) killAll() {
	for _, it := range m.run {
		if it.status == stBuilding {
			it.cancelled = true
			cancel(it)
		}
	}
}

// abortAll stops everything: it kills the running build(s) and drops the queue
// so nothing else starts, marking still-queued items cancelled. Drives the
// dashboard's red Abort button.
func (m *model) abortAll() {
	m.killAll()
	for _, it := range m.run {
		if it.status == stQueued {
			it.cancelled = true
			it.status = stCancelled
		}
	}
	m.queue = nil
}

// dashBands is the grid shown on the build dashboard: only the compile OS
// sections. The Tools actions (Manifest / Verify) run on their own screens and
// are never part of a compile run, so they aren't shown here.
func (m model) dashBands() [][]selColumn {
	b := m.selBands()
	hi := m.compileBands() // the Tools band after them is excluded from the dashboard
	if hi > len(b) {
		hi = len(b)
	}
	return b[:hi]
}

// buildActive reports whether a build is in progress (something building or
// still queued). While true the top sections are locked.
func (m model) buildActive() bool {
	if m.running != -1 || len(m.queue) > 0 {
		return true
	}
	for _, it := range m.run {
		if it.status == stBuilding || it.status == stQueued {
			return true
		}
	}
	return false
}

// aggregateLeaves resolves a (possibly aggregate) target to its concrete leaf
// keys.
func aggregateLeaves(t Target) []string {
	if t.kind != kAggregate {
		return []string{t.Key}
	}
	var out []string
	for _, mk := range t.members {
		if mt, ok := targetByKey(mk); ok {
			out = append(out, aggregateLeaves(mt)...)
		}
	}
	return out
}

// cellRunItems returns the run items a grid cell represents, but only for cells
// that are part of this build — directly chosen or covered by a selected
// "all" / "All binaries". Cells outside the selection stay opaque.
func (m model) cellRunItems(idx int) []*item {
	items := m.runItemsForTarget(m.targets[idx])
	if len(items) == 0 {
		return nil
	}
	// Action cells (Manifest / Verify) show whenever they're in the run;
	// build cells show when selected or covered.
	if m.isAction(idx) || m.cellChecked(idx) {
		return items
	}
	return nil
}

// runItemsForTarget returns the run-queue items a grid cell maps to (itself or
// its aggregate members). Empty when the target isn't part of the run.
func (m model) runItemsForTarget(t Target) []*item {
	leaves := aggregateLeaves(t)
	var out []*item
	for _, it := range m.run {
		for _, k := range leaves {
			if it.t.Key == k {
				out = append(out, it)
				break
			}
		}
	}
	return out
}

// auxItems are run-queue items not represented by any grid cell (e.g. the
// docker build-environment image).
func (m model) auxItems() []*item {
	covered := map[string]bool{}
	for _, t := range m.targets {
		for _, k := range aggregateLeaves(t) {
			covered[k] = true
		}
	}
	var out []*item
	for _, it := range m.run {
		if !covered[it.t.Key] {
			out = append(out, it)
		}
	}
	return out
}

func (m model) indexOf(target *item) int {
	for i, it := range m.run {
		if it == target {
			return i
		}
	}
	return -1
}

// primaryRunIndex picks the run item to open a log for from a cell's members:
// the building one, else the last.
func (m model) primaryRunIndex(items []*item) int {
	best := -1
	for _, it := range items {
		if it.status == stBuilding {
			return m.indexOf(it)
		}
		best = m.indexOf(it)
	}
	return best
}

// combinedStatus folds several builds' statuses into one for an aggregate cell.
func combinedStatus(items []*item) status {
	has := map[status]bool{}
	for _, it := range items {
		has[it.status] = true
	}
	switch {
	case has[stBuilding]:
		return stBuilding
	case has[stQueued]:
		return stQueued
	case has[stFailed]:
		return stFailed
	case has[stCancelled]:
		return stCancelled
	case has[stSkipped]:
		return stSkipped
	default:
		return stDone
	}
}

// focusFirstRunCell parks the cursor on the first grid cell that's part of the
// run, so the build screen opens with a meaningful selection.
func (m *model) focusFirstRunCell() {
	bands := m.selBands()
	for bi, band := range bands {
		for ci, c := range band {
			for ri, idx := range c.items {
				if len(m.cellRunItems(idx)) > 0 {
					m.selBand, m.selCol, m.selRow = bi, ci, ri
					return
				}
			}
		}
	}
}

func (m model) progress() (done, total int) {
	// Count only real build/action items. The docker daemon-start / image-build
	// steps that expand() prepends are env prep, shown separately in the aux
	// banner — counting them would inflate the "N/M done" total.
	aux := map[*item]bool{}
	for _, it := range m.auxItems() {
		aux[it] = true
	}
	for _, it := range m.run {
		if aux[it] {
			continue
		}
		total++
		switch it.status {
		case stDone, stFailed, stCancelled, stSkipped:
			done++
		}
	}
	return
}
