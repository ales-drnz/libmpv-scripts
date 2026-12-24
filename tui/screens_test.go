// Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
// All rights reserved.
// Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

package main

import (
	"fmt"
	"strings"
	"testing"

	tea "github.com/charmbracelet/bubbletea"
	"github.com/charmbracelet/lipgloss"
)

// screenSizes: narrower than usual, the standard size, and a large window.
var screenSizes = [][2]int{{60, 20}, {80, 24}, {120, 40}}

// atEverySize draws every scene of the preview at every size.
func atEverySize(t *testing.T, check func(t *testing.T, m model, view string)) {
	t.Helper()
	host := hostOS
	defer func() { hostOS = host }()
	for name, scene := range scenes {
		for _, sz := range screenSizes {
			t.Run(fmt.Sprintf("%s/%dx%d", name, sz[0], sz[1]), func(t *testing.T) {
				hostOS = host
				m := previewModel(sz[0], sz[1])
				scene(&m)
				check(t, m, m.View())
			})
		}
	}
}

// TestEveryScreenFitsItsTerminal: a view taller than the terminal loses its
// top lines (Bubble Tea draws the last ones), and a wider one loses the ends
// of its lines. At 80x24 the selector lost the header, the tabs and the Apple
// targets, where its cursor starts.
func TestEveryScreenFitsItsTerminal(t *testing.T) {
	atEverySize(t, func(t *testing.T, m model, view string) {
		if h := lipgloss.Height(view); h > m.height {
			t.Errorf("%d lines in a terminal of %d", h, m.height)
		}
		for _, l := range strings.Split(view, "\n") {
			if w := lipgloss.Width(l); w > m.width {
				t.Errorf("a line %d columns wide in a terminal of %d: %q", w, m.width, l)
			}
		}
	})
}

// TestTheCursorIsOnScreen moves through the whole selector, down and up, and
// looks for the cursor after each key.
func TestTheCursorIsOnScreen(t *testing.T) {
	for _, sz := range screenSizes {
		for tab, label := range buildTabLabels {
			m := previewModel(sz[0], sz[1])
			m.buildTab, m.onBuildTabs = tab, true
			for _, key := range []tea.KeyType{tea.KeyDown, tea.KeyUp} {
				for i := 0; i < 30; i++ {
					next := pressKey(m, key)
					if next.onTabs || next.onBuildTabs {
						break
					}
					m = next
					v := m.View()
					found := strings.Contains(v, cursorMark)
					if m.onBuild {
						found = strings.Contains(v, "Build (0 selected)")
					}
					if tab == 2 && m.dockerCursor == len(dockerRowList())-1 {
						found = strings.Contains(v, "Delete all images")
					}
					if !found {
						t.Fatalf("%s at %dx%d: no cursor after %d presses of %v:\n%s", label, sz[0], sz[1], i+1, key, v)
					}
				}
			}
		}
	}
}

// TestResizeKeepsTheCursorOnItsTarget: the number of columns follows the width,
// so the place of a target in the grid changes with it.
func TestResizeKeepsTheCursorOnItsTarget(t *testing.T) {
	m := previewModel(80, 24)
	for i := range m.targets {
		m.buildTab = 0
		if m.isAction(i) {
			m.buildTab = 1
		}
		for _, w := range []int{80, 60, 200, 30, 120, 80} {
			m.focusTarget(i)
			mm, _ := m.Update(tea.WindowSizeMsg{Width: w, Height: 24})
			m = mm.(model)
			if got, ok := m.focusedIdx(m.selBands()); !ok || got != i {
				t.Fatalf("at %d columns the cursor left %s for %d", w, m.targets[i].Key, got)
			}
		}
	}
}

// TestTheCursorStartsOnATargetOfThisHost: it started on macOS arm64, which
// only a Mac builds, with its warning on screen.
func TestTheCursorStartsOnATargetOfThisHost(t *testing.T) {
	host := hostOS
	defer func() { hostOS = host }()
	for _, hostOS = range []string{"linux", "windows", "darwin"} {
		m := newTestModel()
		idx, ok := m.focusedIdx(m.selBands())
		if !ok || !m.targets[idx].Available() {
			t.Errorf("on %s the cursor starts on %s", hostOS, m.targets[idx].Key)
		}
	}
}

// TestTheWarningIsOfTheTabOnScreen: the Tools tab showed the warning of the
// target left under the cursor in Compile.
func TestTheWarningIsOfTheTabOnScreen(t *testing.T) {
	host := hostOS
	defer func() { hostOS = host }()
	hostOS = "linux"
	m := newTestModel()
	for i, tg := range m.targets {
		if tg.Key == "macos-arm64" {
			m.focusTarget(i)
		}
	}
	if m.focusedUnavailReason() == "" {
		t.Fatal("no warning on macOS arm64 on a Linux host")
	}
	m.onBuildTabs = true
	m = pressKey(m, tea.KeyRight)
	if r := m.focusedUnavailReason(); r != "" {
		t.Errorf("Tools shows %q", r)
	}
}

// TestAFailedBuildShowsItsError: the dashboard counted the errors, and the
// line itself was only in the log.
func TestAFailedBuildShowsItsError(t *testing.T) {
	m := previewModel(80, 24)
	scenes["dash-failed"](&m)
	if v := m.View(); !strings.Contains(v, "undefined reference to `foo'") {
		t.Errorf("no error line:\n%s", v)
	}
}

// TestTheNameOfEveryBinaryIsShort: the module of the web kept its ".zip".
func TestTheNameOfEveryBinaryIsShort(t *testing.T) {
	for file, want := range map[string]string{
		"libmpv_linux-x86_64.so": "linux-x86_64", "libmpv_web.zip": "web",
		"libmpv_macos.xcframework.zip": "macos", "libmpv_windows-arm64.dll": "windows-arm64",
	} {
		if got := vShortName(file); got != want {
			t.Errorf("%s: %q, not %q", file, got, want)
		}
	}
}

// TestTheVerifyCountsAreInColumns: a number of a kind stands under the others
// of its kind, in the list of the binaries and in the checks of one.
func TestTheVerifyCountsAreInColumns(t *testing.T) {
	m := previewModel(120, 40)
	scenes["verify"](&m)
	for _, glyph := range []string{"✓", "⚠", "✗", "∅"} {
		cols := map[string]map[int]bool{"list": {}, "checks": {}}
		part := "list"
		for _, l := range strings.Split(m.View(), "\n") {
			if strings.HasPrefix(l, "Checks — ") {
				part = "checks"
			}
			if i := strings.LastIndex(l, " "+glyph); i > 24 && l[i-1] >= '0' && l[i-1] <= '9' && !strings.Contains(l, "binaries") {
				cols[part][lipgloss.Width(l[:i])] = true
			}
		}
		for part, c := range cols {
			if len(c) > 1 {
				t.Errorf("%s: %s stands in %d columns", part, glyph, len(c))
			}
		}
	}
}
