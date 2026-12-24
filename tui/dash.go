// Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
// All rights reserved.
// Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

// A run: its queue and its keys.

package main

import (
	"time"

	tea "github.com/charmbracelet/bubbletea"
)

// begin builds the run queue from the selection and starts it. expand()
// resolves order, de-dups, and prepends the Docker image build when a Docker
// target needs it.
func (m *model) begin() {
	_, keys := m.selection()
	if len(keys) == 0 {
		m.notice = "Nothing selected: Space selects a target"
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
// dashboard.
func (m *model) startRun(keys []string) {
	if len(keys) == 0 || m.ctx == nil {
		return
	}
	m.ctx.androidForceDocker = m.settings.ForceAndroidDocker // honor the Docker-tab toggle
	tg, err := m.ctx.expand(keys)
	if err != nil {
		m.notice = err.Error()
		return
	}
	m.run, m.queue = nil, nil
	for i, t := range tg {
		m.run = append(m.run, &item{t: t, status: stQueued})
		m.queue = append(m.queue, i)
	}
	m.skipNote = false
	m.runFrom = m.screen
	m.screen = scDash
	m.runCur, m.follow = 0, true
	m.startNext()
}

func (m model) keyDash(k string) (tea.Model, tea.Cmd) {
	if len(m.run) == 0 {
		return m.leaveTo(scSelect)
	}
	it := m.run[m.runCur]
	switch k {
	case "up", "k":
		m.runCur = maxInt(0, m.runCur-1)
		m.follow = m.runCur == m.running
	case "down", "j":
		m.runCur = clampInt(m.runCur+1, 0, len(m.run)-1)
		m.follow = m.runCur == m.running
	case "enter", " ":
		m.openLog(m.runCur, "", scDash)
	case "c":
		name := it.name()
		switch {
		case it.status != stQueued && it.status != stBuilding:
		case !m.again("c " + it.t.Key):
			m.notice = "Press c again to cancel " + name
		case it.status == stBuilding:
			it.cancelled = true
			cancel(it)
		default:
			it.status = stCancelled
			for q, i := range m.queue {
				if i == m.runCur {
					m.queue = append(append([]int{}, m.queue[:q]...), m.queue[q+1:]...)
					break
				}
			}
		}
	case "x":
		if !m.buildActive() {
			break
		}
		if m.again("x") {
			m.abortAll()
		} else {
			m.notice = "Press x again to stop every build"
		}
	case "esc":
		if !m.buildActive() {
			return m.leaveTo(m.runFrom)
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
	if m.follow {
		m.runCur = idx
	}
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

// abortAll stops everything: it kills the running build and drops the queue
// so nothing else starts, marking still-queued items cancelled.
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

// buildActive reports whether a build is in progress (something building or
// still queued). While true the tabs are locked.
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

// prepItems are the steps of a run that only prepare it: starting Docker and
// building its image.
func (m model) prepItems() []*item {
	var out []*item
	for _, it := range m.run {
		if it.t.Group == "Docker" {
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
