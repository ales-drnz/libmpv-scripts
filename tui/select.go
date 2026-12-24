// Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
// All rights reserved.
// Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

// The Build tab: the platforms, what is selected and the keys.

package main

import (
	"os"
	"os/exec"
	"strings"

	tea "github.com/charmbracelet/bubbletea"
)

// osGroups are the platforms, in the order of the list. The ones this host
// cannot build come after the others.
var osGroups = []string{"macOS", "iOS", "tvOS", "Android", "Linux", "Windows", "Tizen", "webOS", "OHOS", "Web"}

// platform is one row: its architectures, as indices into m.targets.
type platform struct {
	group string
	archs []int
	ok    bool // this host builds at least one of them
}

// platforms are the rows of the list.
func (m model) platforms() []platform {
	var here, elsewhere []platform
	for _, g := range osGroups {
		p := platform{group: g}
		for i, t := range m.targets {
			if t.Group == g && !t.isWhole() {
				p.archs = append(p.archs, i)
				p.ok = p.ok || t.Available()
			}
		}
		if p.ok {
			here = append(here, p)
		} else {
			elsewhere = append(elsewhere, p)
		}
	}
	return append(here, elsewhere...)
}

// isWhole reports whether a target is its whole platform. The list has no
// entry for it: it stands for all the architectures selected.
func (t Target) isWhole() bool { return strings.HasPrefix(t.Label, "all") }

// place is the row and the position in the row of the target under the cursor.
func (m model) place(ps []platform) (row, col int) {
	for r, p := range ps {
		for c, i := range p.archs {
			if i == m.cur {
				return r, c
			}
		}
	}
	return 0, 0
}

// moveRow goes up or down to a platform this host builds, at the same position
// or at the first architecture it builds.
func (m *model) moveRow(dir int) {
	ps := m.platforms()
	r, c := m.place(ps)
	r += dir
	if r < 0 || r >= len(ps) || !ps[r].ok {
		return
	}
	archs := ps[r].archs
	m.cur = archs[clampInt(c, 0, len(archs)-1)]
	for _, i := range archs {
		if m.targets[m.cur].Available() {
			break
		}
		m.cur = i
	}
}

func (m *model) moveCol(dir int) {
	ps := m.platforms()
	r, c := m.place(ps)
	m.cur = ps[r].archs[clampInt(c+dir, 0, len(ps[r].archs)-1)]
}

// buildable are the targets of the list this host builds.
func (m model) buildable() []int {
	var out []int
	for _, p := range m.platforms() {
		for _, i := range p.archs {
			if m.targets[i].Available() {
				out = append(out, i)
			}
		}
	}
	return out
}

// toggleSet selects the targets, or clears them when all of them are selected.
func (m *model) toggleSet(set []int) {
	on := false
	for _, i := range set {
		on = on || !m.selected[i]
	}
	for _, i := range set {
		if on {
			m.selected[i] = true
		} else {
			delete(m.selected, i)
		}
	}
}

// hasEmsdk reports whether the build of the web finds its compiler.
func hasEmsdk() bool {
	_, err := exec.LookPath("emcc")
	return err == nil || os.Getenv("EMSDK") != ""
}

// selection is the selected targets in the order of the list, and their keys
// for the build. A platform with every architecture selected is built whole:
// for Apple that is one universal framework.
func (m model) selection() (picked []int, keys []string) {
	for _, p := range m.platforms() {
		var mine []string
		for _, i := range p.archs {
			if m.selected[i] && m.targets[i].Available() {
				picked = append(picked, i)
				mine = append(mine, m.targets[i].Key)
			}
		}
		if len(mine) == len(p.archs) && len(mine) > 1 {
			for _, t := range m.targets {
				if t.Group == p.group && t.isWhole() {
					mine = []string{t.Key}
				}
			}
		}
		keys = append(keys, mine...)
	}
	return picked, keys
}

func (m model) keySelect(k string) (tea.Model, tea.Cmd) {
	switch k {
	case "up", "k":
		m.moveRow(-1)
	case "down", "j":
		m.moveRow(1)
	case "left", "h":
		m.moveCol(-1)
	case "right", "l":
		m.moveCol(1)
	case " ":
		if m.targets[m.cur].Available() {
			m.toggleSet([]int{m.cur})
		}
	case "a":
		ps := m.platforms()
		r, _ := m.place(ps)
		var set []int
		for _, i := range ps[r].archs {
			if m.targets[i].Available() {
				set = append(set, i)
			}
		}
		m.toggleSet(set)
	case "A":
		var set []int
		for _, i := range m.buildable() {
			if m.targets[i].Group != "Web" || m.emsdk {
				set = append(set, i)
			}
		}
		m.toggleSet(set)
	case "enter":
		m.begin()
	}
	return m, nil
}
