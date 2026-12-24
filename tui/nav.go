// Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
// All rights reserved.
// Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

// The five tabs, and moving between them.

package main

import (
	tea "github.com/charmbracelet/bubbletea"
)

// tab is one of the screens of the bar at the top; its number is its key.
type tab struct {
	screen screen
	label  string
}

var tabs = []tab{
	{scSelect, "Build"},
	{scTools, "Tools"},
	{scDocker, "Docker"},
	{scSettings, "Settings"},
	{scDeps, "Deps"},
}

// tabOf is the tab lit for a screen: a run, a log or a report belongs to the
// tab it was started from.
func (m model) tabOf(s screen) int {
	switch s {
	case scDash:
		s = m.runFrom
	case scLog:
		return m.tabOf(m.logReturn)
	case scVerify, scUpdateCacert:
		s = scTools
	}
	for i, t := range tabs {
		if t.screen == s {
			return i
		}
	}
	return 0
}

// idle reports whether the tabs can be switched: not in a log, and not while
// something runs.
func (m model) idle() bool {
	switch m.screen {
	case scLog:
		return false
	case scDash, scVerify:
		return !m.buildActive()
	case scUpdateCacert:
		return !m.ucRunning
	}
	return true
}

// tabKey is the screen a key switches to, from any idle screen.
func (m model) tabKey(k string) (screen, bool) {
	cur := m.tabOf(m.screen)
	switch k {
	case "1", "2", "3", "4", "5":
		return tabs[k[0]-'1'].screen, true
	case "tab":
		return tabs[(cur+1)%len(tabs)].screen, true
	case "shift+tab":
		return tabs[(cur+len(tabs)-1)%len(tabs)].screen, true
	case "b":
		return scSelect, true
	case "s":
		return scSettings, true
	case "d":
		return scDeps, true
	}
	return 0, false
}

// leaveTo goes to a screen, or out of the program for scQuit. Settings with
// changes that are not saved ask first.
func (m model) leaveTo(dest screen) (tea.Model, tea.Cmd) {
	if m.screen == scSettings && dest != scSettings && m.isDirty() {
		m.confirmPending = true
		m.confirmDest = dest
		m.confirmCur = 0
		return m, nil
	}
	return m.navTo(dest)
}

func (m model) navTo(dest screen) (tea.Model, tea.Cmd) {
	switch dest {
	case scQuit:
		m.killAll()
		return m, tea.Quit
	case scSettings:
		if m.screen != scSettings {
			m = m.gotoSettings()
		}
	case scDeps:
		m.depScroll = 0
	case scDocker:
		m.startDockerRefresh() // the status fills in when the query returns
	}
	m.screen = dest
	return m, nil
}

// gotoSettings opens the Settings with the saved state to edit.
func (m model) gotoSettings() model {
	m.setEnabled = m.settings.enabledSet()
	m.confirmPending = false
	m.screen = scSettings
	m.rebuildSetRows()
	m.setCur = m.firstSelectableRow()
	return m
}

// again is true at the second press of a key that stops or deletes something;
// the first one asks for it.
func (m *model) again(what string) bool {
	if m.wasArmed == what {
		return true
	}
	m.armed = what
	return false
}
