// Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
// All rights reserved.
// Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

// How a run is drawn: a row for each build, and the end of the log of the one
// under the cursor.

package main

import (
	"fmt"
	"strings"
	"time"

	"github.com/charmbracelet/lipgloss"
)

const (
	runNameW  = 21 // "macOS all (universal)"
	runStateW = 21 // "2: libplacebo, 4 of 9"
	runTimeW  = 10
)

func (m model) viewDash() string {
	active := m.buildActive()

	left, right := dimStyle.Render("The logs are in builds/logs"), pill("x Stop all", cFail, true)
	if !active {
		left, right = dimStyle.Render("The libraries go to builds/release, the logs to builds/logs"), pill("esc Back", cAccent, true)
	}
	if m.skipNote {
		left = warnStyle.Render("A build failed: the ones left were skipped (see Tools)")
	}
	if m.notice != "" {
		left = warnStyle.Render(m.notice)
	}
	head, foot := m.head(""), m.foot(left, right)
	room := m.room(head, foot)

	body := func(w int) string {
		if len(m.run) == 0 {
			return ""
		}
		out := []string{m.runTitle(w)}
		if room > 12 {
			out = append(out, "")
		}
		var rows []string
		for i, it := range m.run {
			rows = append(rows, m.runRow(it, w, i == m.runCur))
		}
		if h := maxInt(3, room-8); len(rows) > h { // the log keeps some lines
			for i, it := range m.run {
				rows[i] = m.runRow(it, w-2, i == m.runCur)
			}
			rows = strings.Split(scrollView(rows, h, clampInt(m.runCur-h/2, 0, len(rows)-h), w), "\n")
		}
		out = append(out, rows...)
		if room > 12 {
			out = append(out, "")
		}
		it := m.run[clampInt(m.runCur, 0, len(m.run)-1)]
		out = append(out, divider(it.name(), counterBar(it.cnt), w))
		if e, seen := it.firstError(), maxInt(0, len(it.log)-(room-len(out))); e != "" && it.errorLine() < seen {
			out = append(out, failStyle.Render(truncate(e, w)))
		}
		tail := it.log[maxInt(0, len(it.log)-maxInt(1, room-len(out))):]
		if len(tail) == 0 {
			out = append(out, faintStyle.Render("no output yet"))
		}
		for i, l := range tail {
			out = append(out, logLine(l, w, active && i == len(tail)-1))
		}
		return strings.Join(out, "\n")
	}
	return m.layout(head, body, foot, -1)
}

// runTitle says how the run is going, how much is done and since when.
func (m model) runTitle(w int) string {
	done, failed, stopped := 0, 0, 0
	var from, to time.Time
	for _, it := range m.run {
		switch it.status {
		case stDone:
			done++
		case stFailed:
			failed++
		case stCancelled, stSkipped:
			stopped++
		}
		if !it.start.IsZero() && (from.IsZero() || it.start.Before(from)) {
			from = it.start
		}
		if it.end.After(to) {
			to = it.end
		}
	}
	word, c := "DONE", cOK
	switch {
	case m.buildActive():
		word, c, to = "BUILDING", cRun, time.Now()
	case failed > 0:
		word, c = "FAILED", cFail
	case stopped > 0:
		word, c = "STOPPED", cCancel
	}
	took := ""
	if !from.IsZero() && to.After(from) {
		took = formatDur(to.Sub(from))
	}
	return ends(lipgloss.NewStyle().Bold(true).Foreground(c).Render(word)+
		dimStyle.Render(fmt.Sprintf("   %d of %d done", done, len(m.run))), textStyle.Render(took), w)
}

func (m model) runRow(it *item, w int, cursor bool) string {
	glyph, gs := m.glyphFor(it.status)
	name := textStyle
	switch {
	case cursor:
		name = brightStyle
	case it.status == stQueued || it.status == stSkipped:
		name = dimStyle
	}
	segs := []seg{{glyph + " ", gs}, {padTrunc(it.name(), runNameW) + "  ", name}}
	if bar := clampInt(w-3-(2+runNameW+2)-(2+runStateW)-runTimeW, 0, 40); bar >= 4 {
		segs = append(append(segs, it.stepBar(bar, gs.GetForeground())...), seg{"  ", textStyle})
	}
	segs = append(segs, seg{padTrunc(it.stateText(), runStateW), gs})
	return line(w, cursor, segs, seg{it.took(), dimStyle})
}

// name is the name of a build in the list of a run.
func (it *item) name() string {
	switch {
	case it.t.Key == "docker-start":
		return "Docker"
	case it.t.kind == kImage:
		for _, im := range dockerImages() {
			if im.stage == it.t.image {
				return im.label + " image"
			}
		}
	}
	return it.t.fullLabel()
}

// took is how long a build has been running, or took.
func (it *item) took() string {
	switch {
	case it.start.IsZero():
		return ""
	case it.status == stBuilding:
		return formatDur(time.Since(it.start))
	}
	return formatDur(it.end.Sub(it.start))
}

// firstError is the first error line of a build that failed: the lines after
// it are mostly its consequences.
func (it *item) firstError() string {
	if it.status != stFailed { // errorLine reads the whole log, and this runs at every line
		return ""
	}
	if i := it.errorLine(); i >= 0 {
		return "✗ " + strings.TrimSpace(strings.TrimPrefix(it.log[i], "✗"))
	}
	return ""
}

// errorLine is the index of the first error in the log, -1 for none.
func (it *item) errorLine() int {
	for i, l := range it.log {
		if classify(l) == clErr {
			return i
		}
	}
	return -1
}

// lastLogLine returns the most recent non-empty line of an item's output.
func lastLogLine(it *item) string {
	for i := len(it.log) - 1; i >= 0; i-- {
		if s := strings.TrimSpace(it.log[i]); s != "" {
			return s
		}
	}
	return ""
}

func statusWord(st status) string {
	switch st {
	case stBuilding:
		return "building"
	case stDone:
		return "done"
	case stFailed:
		return "failed"
	case stCancelled:
		return "cancelled"
	case stSkipped:
		return "skipped"
	default:
		return "queued"
	}
}

func (m model) glyphFor(st status) (string, lipgloss.Style) {
	switch st {
	case stBuilding:
		return spinnerFrames[m.spinPos], lipgloss.NewStyle().Foreground(cRun)
	case stDone:
		return "✓", okStyle
	case stFailed:
		return "✗", failStyle
	case stCancelled:
		return "⊘", lipgloss.NewStyle().Foreground(cCancel)
	case stSkipped:
		return "↷", faintStyle
	default:
		return "·", faintStyle
	}
}
