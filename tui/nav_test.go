// Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
// All rights reserved.
// Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

package main

import (
	"strings"
	"testing"

	tea "github.com/charmbracelet/bubbletea"
)

const (
	enterKey = tea.KeyEnter
	downKey  = tea.KeyDown
)

// press feeds a key string through the model's key handler and returns the
// updated model.
func press(m model, k string) model {
	mm, _ := m.handleKey(tea.KeyMsg{Type: tea.KeyRunes, Runes: []rune(k)})
	return mm.(model)
}

// pressKey feeds a named key (e.g. "up", "enter") through the handler.
func pressKey(m model, t tea.KeyType) model {
	mm, _ := m.handleKey(tea.KeyMsg{Type: t})
	return mm.(model)
}

// quits reports whether a key leaves the program.
func quits(m model, k string) bool {
	_, cmd := m.handleKey(tea.KeyMsg{Type: tea.KeyRunes, Runes: []rune(k)})
	if cmd == nil {
		return false
	}
	_, ok := cmd().(tea.QuitMsg)
	return ok
}

func viewHas(m model, s string) bool { return strings.Contains(m.View(), s) }

func newTestModel() model {
	return initialModel(nil)
}

// TestTheNumbersOpenTheTabs from every tab, and Tab goes around them.
func TestTheNumbersOpenTheTabs(t *testing.T) {
	for _, from := range tabs {
		m := newTestModel()
		m.screen = from.screen
		for i, to := range tabs {
			if got := press(m, string(rune('1'+i))); got.screen != to.screen {
				t.Errorf("%d from %s opens screen %d", i+1, from.label, got.screen)
			}
		}
	}
	m := newTestModel()
	for i := range tabs {
		if m = pressKey(m, tea.KeyTab); m.screen != tabs[(i+1)%len(tabs)].screen {
			t.Fatalf("Tab %d opens screen %d", i+1, m.screen)
		}
	}
	if m = pressKey(m, tea.KeyShiftTab); m.screen != scDeps {
		t.Errorf("Shift+Tab from Build opens screen %d", m.screen)
	}
}

// TestSettingsAskBeforeLeaving: another tab, Esc and q ask to save changes,
// and go where they were going after the answer.
func TestSettingsAskBeforeLeaving(t *testing.T) {
	dirty := press(newTestModel(), "4")
	dirty.moveSetCur(1)
	dirty = press(dirty, " ")
	if !dirty.isDirty() {
		t.Fatal("the switch changed nothing")
	}
	for _, k := range []string{"5", "q", "\x1b"} {
		m := dirty
		if k == "\x1b" {
			m = pressKey(m, tea.KeyEsc)
		} else {
			m = press(m, k)
		}
		if !m.confirmPending || m.screen != scSettings {
			t.Errorf("%q left without asking", k)
		}
	}
	m := press(dirty, "5")
	m = pressKey(m, tea.KeyRight) // Discard
	if m = pressKey(m, enterKey); m.screen != scDeps || m.isDirty() {
		t.Errorf("after Discard: screen %d, dirty %v", m.screen, m.isDirty())
	}
	if m := press(dirty, "4"); m.confirmPending || !m.isDirty() {
		t.Error("the key of the open tab asked, or lost the changes")
	}
}

// running is a model with a build going on and one queued.
func running() model {
	m := previewModel(80, 24)
	scenes["dash"](&m)
	return m
}

// TestARunLocksTheTabs, and unlocks them at its end.
func TestARunLocksTheTabs(t *testing.T) {
	m := running()
	for _, k := range []string{"1", "4", "b", "s", "d"} {
		if got := press(m, k); got.screen != scDash {
			t.Errorf("%s left a running build for screen %d", k, got.screen)
		}
	}
	if got := pressKey(m, tea.KeyEsc); got.screen != scDash {
		t.Errorf("Esc left a running build for screen %d", got.screen)
	}
	m.run[1].status, m.run[2].status, m.running = stDone, stDone, -1
	if got := pressKey(m, tea.KeyEsc); got.screen != scSelect {
		t.Errorf("Esc after the end opens screen %d", got.screen)
	}
	if got := press(m, "4"); got.screen != scSettings {
		t.Errorf("4 after the end opens screen %d", got.screen)
	}
}

// TestStoppingAsksTwice: one press of x, c or q does not lose an hour of work,
// and another key in between takes it back.
func TestStoppingAsksTwice(t *testing.T) {
	for _, k := range []string{"x", "c", "q"} {
		m := press(running(), k)
		if m.run[1].cancelled || !viewHas(m, "Press "+k+" again") {
			t.Errorf("%s: cancelled %v\n%s", k, m.run[1].cancelled, m.View())
		}
		if quits(running(), "q") {
			t.Fatal("one q quits a running build")
		}
		if back := press(pressKey(m, tea.KeyUp), k); back.run[1].cancelled {
			t.Errorf("%s: another key in between did not take it back", k)
		}
	}
	if m := press(press(running(), "x"), "x"); !m.run[1].cancelled || m.run[2].status != stCancelled {
		t.Error("x twice did not stop every build")
	}
	if m := press(running(), "q"); !quits(m, "q") {
		t.Error("q twice does not quit")
	}
	m := running()
	m.queue = []int{2}
	m = pressKey(m, downKey)
	m = press(press(m, "c"), "c")
	if m.run[1].cancelled || m.run[2].status != stCancelled || len(m.queue) != 0 {
		t.Error("c twice on a queued build did not take it out of the queue")
	}
}

// TestTheSecondCIsForTheSameBuild: a build that ends between the two presses
// moves the cursor to the next one, which nobody asked to cancel.
func TestTheSecondCIsForTheSameBuild(t *testing.T) {
	m := running()
	m.queue = []int{2}
	m = press(m, "c")
	m.run[1].status, m.runCur = stDone, 2
	m = press(m, "c")
	if m.run[2].status == stCancelled || !viewHas(m, "Press c again") {
		t.Errorf("the second c cancelled another build\n%s", m.View())
	}
}

// TestDeletingAnImageAsksTwice: Enter on an image deleted it at once.
func TestDeletingAnImageAsksTwice(t *testing.T) {
	m := previewModel(80, 24)
	scenes["docker"](&m)
	m.dockerCursor = 0
	if dockerToggle() {
		m.dockerCursor = 1
	}
	if m = pressKey(m, enterKey); m.dockerBusy != "" {
		t.Error("Enter deletes the image")
	}
	for _, k := range []string{"x", "X"} {
		if m = press(m, k); m.dockerBusy != "" || !viewHas(m, "Press "+k+" again") {
			t.Errorf("one %s deletes:\n%s", k, m.View())
		}
	}
}

// TestTheKeysAreListed: ? opens the list of every screen, and any key closes
// it without doing anything else.
func TestTheKeysAreListed(t *testing.T) {
	for name, scene := range scenes {
		m := previewModel(100, 30)
		scene(&m)
		if m.confirmPending || m.cleanPending || m.keysOn {
			continue
		}
		screen := m.screen
		if m = press(m, "?"); !viewHas(m, "any key closes") {
			t.Errorf("%s: no list of keys", name)
		}
		if m = press(m, "q"); m.keysOn || m.screen != screen {
			t.Errorf("%s: q did not only close the list", name)
		}
	}
}
