// Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
// All rights reserved.
// Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

// The Docker tab: the images of the toolchains, each with its state and size.
// One is built like any target, on the screen of a run; deleting happens in
// the background.

package main

import (
	"fmt"
	"strings"

	tea "github.com/charmbracelet/bubbletea"
	"github.com/charmbracelet/lipgloss"
)

// dockerActionDoneMsg signals a finished background delete so the model can
// clear the busy flag and re-read the image status.
type dockerActionDoneMsg struct{}

// dockerStateMsg carries the result of a background image-status query.
type dockerStateMsg struct {
	up    bool
	state map[string]dockerImageStatus
}

// startDockerRefresh reads the state of the daemon and of the images in the
// background: they are subprocesses, and in the key handler they would stall
// the screen. The last known state shows until the answer comes.
func (m *model) startDockerRefresh() {
	m.dockerChecking = true
	sub := m.sub
	go func() {
		up := dockerDaemonRunning()
		sub <- dockerStateMsg{up: up, state: queryDockerImages(up)}
	}()
}

// dockerToggle reports whether the tab starts with the "Android in Docker"
// option: only a Mac can build Android without Docker.
func dockerToggle() bool { return hostOS == "darwin" }

// dockerRow is the image under the cursor, nil on the option.
func (m model) dockerRow() *dockerImage {
	i := m.dockerCursor
	if dockerToggle() {
		i--
	}
	if i < 0 {
		return nil
	}
	return &dockerImages()[clampInt(i, 0, len(dockerImages())-1)]
}

// startDockerDelete removes the given stages in the background, then posts a
// dockerActionDoneMsg so Update refreshes the status.
func (m *model) startDockerDelete(stages []string, busy string) {
	if len(stages) == 0 || m.dockerBusy != "" {
		return
	}
	m.dockerBusy = busy
	sub := m.sub
	go func() {
		for _, s := range stages {
			_ = deleteDockerImage(s)
		}
		sub <- dockerActionDoneMsg{}
	}()
}

// presentStages returns the stages whose image currently exists on disk.
func (m model) presentStages() []string {
	var out []string
	for _, im := range dockerImages() {
		if m.dockerState[im.stage].present {
			out = append(out, im.stage)
		}
	}
	return out
}

func (m model) keyDocker(k string) (tea.Model, tea.Cmd) {
	last := len(dockerImages()) - 1
	if dockerToggle() {
		last++
	}
	im := m.dockerRow()
	switch k {
	case "up", "k":
		m.dockerCursor = maxInt(0, m.dockerCursor-1)
	case "down", "j":
		m.dockerCursor = clampInt(m.dockerCursor+1, 0, last)
	case "esc":
		return m.leaveTo(scSelect)
	case "enter", " ":
		switch {
		case im == nil:
			m.flip(&m.settings.ForceAndroidDocker)
		case m.dockerBusy != "":
		case m.dockerState[im.stage].present:
			m.notice = "The " + im.label + " image is there: x deletes it"
		default:
			m.startRun([]string{"docker-image-" + im.stage})
		}
	case "x":
		switch {
		case im == nil || !m.dockerState[im.stage].present || m.dockerBusy != "":
		case m.again("x"):
			m.startDockerDelete([]string{im.stage}, im.stage)
		default:
			m.notice = "Press x again to delete the " + im.label + " image"
		}
	case "X":
		switch n := len(m.presentStages()); {
		case n == 0 || m.dockerBusy != "":
		case m.again("X"):
			m.startDockerDelete(m.presentStages(), "all")
		default:
			m.notice = fmt.Sprintf("Press X again to delete all the images (%d)", n)
		}
	}
	return m, nil
}

func (m model) viewDocker() string {
	running := lipgloss.NewStyle().Foreground(cRun)
	body := func(w int) string {
		var b strings.Builder
		if dockerToggle() {
			mark, ms := markOff, dimStyle
			if m.settings.ForceAndroidDocker {
				mark, ms = markOn, okStyle
			}
			writeLine(&b, line(w, m.dockerCursor == 0, []seg{{mark + " ", ms},
				{"Build Android in Docker", textStyle}, {"  slower than the NDK of macOS", dimStyle}}, seg{}))
			writeLine(&b)
		}
		title := fmt.Sprintf("%d of %d present", len(m.presentStages()), len(dockerImages()))
		if !m.dockerChecked && !m.dockerDaemonUp {
			title = ""
		}
		writeLine(&b, heading("IMAGES", title))
		writeLine(&b)
		cur := m.dockerRow()
		for _, im := range dockerImages() {
			st := m.dockerState[im.stage]
			focused := cur != nil && cur.stage == im.stage
			mark, ms, size, ns := markOff, faintStyle, "missing", textStyle
			if st.present {
				mark, ms, size = markOn, okStyle, st.size
			}
			if m.dockerBusy == im.stage || (m.dockerBusy == "all" && st.present) {
				mark, ms, size = spinnerFrames[m.spinPos], running, "deleting"
			}
			if focused {
				ns = brightStyle
			}
			writeLine(&b, line(w, focused, []seg{{mark + " ", ms}, {padTrunc(im.label, 10), ns},
				{padTrunc(size, 10), ms}, {im.desc, dimStyle}}, seg{}))
		}
		return b.String()
	}

	var left string
	switch {
	case m.notice != "":
		left = warnStyle.Render(m.notice)
	case m.dockerChecking && !m.dockerChecked:
		left = running.Render(spinnerFrames[m.spinPos] + " Asking Docker")
	case !m.dockerDaemonUp:
		left = warnStyle.Render("Docker is not running: a build starts it")
	}
	button := pill("⏎ Build image", cOK, true)
	if im := m.dockerRow(); im == nil {
		button = pill("⏎ Switch", cAccent, true)
	} else if m.dockerState[im.stage].present {
		button = pill("x Delete", cFail, true)
	}
	return m.layout(m.head(""), body, m.foot(left, button), -1)
}
