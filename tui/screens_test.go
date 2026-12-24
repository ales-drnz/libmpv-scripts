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

// TestTheCursorIsOnScreen moves through every list, down and up, and looks for
// the cursor after each key.
func TestTheCursorIsOnScreen(t *testing.T) {
	for _, sz := range screenSizes {
		for _, scene := range []string{"build", "tools", "docker", "settings", "settings-filters", "dash-all"} {
			m := previewModel(sz[0], sz[1])
			scenes[scene](&m)
			for _, key := range []tea.KeyType{tea.KeyDown, tea.KeyUp} {
				for i := 0; i < 120; i++ {
					m = pressKey(m, key)
					if v := m.View(); strings.Count(v, cursorMark) != 1 {
						t.Fatalf("%s at %dx%d: no cursor after %d presses of %v:\n%s", scene, sz[0], sz[1], i+1, key, v)
					}
				}
			}
		}
	}
}

// TestEveryTargetIsReached: the arrows reach every target this host builds.
func TestEveryTargetIsReached(t *testing.T) {
	host := hostOS
	defer func() { hostOS = host }()
	for _, hostOS = range []string{"linux", "windows", "darwin"} {
		m := newTestModel()
		seen := map[int]bool{}
		for range osGroups {
			for i := 0; i < 4; i++ {
				m = pressKey(m, tea.KeyLeft)
			}
			for i := 0; i < 4; i++ {
				seen[m.cur] = true
				m = pressKey(m, tea.KeyRight)
			}
			m = pressKey(m, tea.KeyDown)
		}
		for _, i := range m.buildable() {
			if !seen[i] {
				t.Errorf("on %s the arrows do not reach %s", hostOS, m.targets[i].Key)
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
		if m := newTestModel(); !m.targets[m.cur].Available() {
			t.Errorf("on %s the cursor starts on %s", hostOS, m.targets[m.cur].Key)
		}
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
	for i := 0; i < 50; i++ { // and it stays when the log goes on
		m.run[1].feed("a line after it")
	}
	if v := m.View(); strings.Count(v, "undefined reference to `foo'") != 1 {
		t.Errorf("the error is not over the end of the log, once:\n%s", v)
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
			if strings.HasPrefix(l, " ── ") {
				part = "checks"
			}
			if i := strings.LastIndex(l, " "+glyph); i > 24 && l[i-1] >= '0' && l[i-1] <= '9' && !strings.Contains(l, "libraries") {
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
