// Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
// All rights reserved.
// Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

// How the dashboard of a run is drawn.

package main

import (
	"fmt"
	"strings"
	"time"

	"github.com/charmbracelet/lipgloss"
)

// viewDash is the build screen: the SAME target grid as the selector, but in
// "running" mode — selected targets show their live status glyph, unselected
// ones stay opaque, and the Settings/Dependencies sections are darkened (you
// can't change settings mid-build). A readout line under the grid shows the
// focused build's notifications; Enter opens its log.
func (m model) viewDash() string {
	var b strings.Builder
	locked := m.buildActive()
	writeLine(&b, renderHeader(0, -1, m.width, locked))

	// progress summary: bar + done count + total ℹ/⚠/✗ across all builds
	done, total := m.progress()
	var ti, tw, te int
	for _, it := range m.run {
		ti += it.cnt.info
		tw += it.cnt.warn
		te += it.cnt.errs
	}
	bar := progressBar(done, total, clampInt(m.width/3, 8, 40))
	writeLine(&b,
		bar,
		"  ",
		dimStyle.Render(fmt.Sprintf("%d/%d done", done, total)),
		dimStyle.Render("   "),
		counterBar(ti, tw, te),
	)

	// aux run items that have no grid cell (e.g. the docker daemon-start / image
	// build steps prepended by expand()) — set off from the progress bar by a
	// blank line so they don't read as glued to it.
	if aux := m.auxItems(); len(aux) > 0 {
		b.WriteString("\n")
		for _, it := range aux {
			glyph, gstyle := m.glyph(it)
			label := it.t.fullLabel()
			if strings.HasPrefix(it.t.Key, "docker-") {
				label = dockerStepMsg(it.t.Key)
			}
			// While an image is building, surface the live build step (the last
			// captured output line) on this same row — replaced each frame — so
			// it's real progress, not a static "first run" message.
			if it.status == stBuilding && strings.HasPrefix(it.t.Key, "docker-image-") {
				if cur := dockerProgressLine(lastLogLine(it)); cur != "" {
					stage := strings.TrimPrefix(it.t.Key, "docker-image-")
					label = stage + " image  ·  " + cur
				}
			}
			text := label + "  " + m.timeCell(it)
			writeLine(&b, gstyle.Render(glyph), " ", dimStyle.Render(truncate(text, maxInt(8, m.width-2))))
		}
	}

	// Build-outcome notice sits BELOW the prep/docker steps (not glued to the
	// progress bar), separated by a blank line.
	if m.skipNote {
		b.WriteByte('\n')
		writeLine(&b,
			warnStyle.Render("⚠ a build failed — remaining builds were auto-skipped"),
			dimStyle.Render("  (toggle in Tools)"),
		)
	}
	head := b.String() + "\n"
	b.Reset()

	// the grid, run-mode cells
	cell := func(idx int, focused bool) string {
		t := m.targets[idx]
		items := m.cellRunItems(idx)
		inRun := len(items) > 0
		glyph, gstyle := "·", faintStyle
		if inRun {
			glyph, gstyle = m.glyphFor(combinedStatus(items))
		}
		if focused {
			return hiStyle.Render(padTrunc("▷ "+glyph+" "+t.Label, dashRowW))
		}
		ls := faintStyle
		if inRun {
			ls = textStyle
		}
		return "  " + gstyle.Render(glyph) + " " + ls.Render(padTrunc(t.Label, dashRowW-4))
	}
	b.WriteString(m.renderDashBoxes(cell))

	// focused-build readout — the notifications "on the side", for the cell
	// under the cursor.
	bands := m.dashBands()
	readout := dimStyle.Render("move the cursor over a build to see its status")
	if idx, ok := m.focusedIdx(bands); ok {
		if items := m.cellRunItems(idx); len(items) > 0 {
			st := combinedStatus(items)
			glyph, gstyle := m.glyphFor(st)
			var ci, cw, ce int
			for _, it := range items {
				ci += it.cnt.info
				cw += it.cnt.warn
				ce += it.cnt.errs
			}
			readout = gstyle.Render(glyph+" "+m.targets[idx].fullLabel()) +
				dimStyle.Render("    "+statusWord(st)) +
				dimStyle.Render("    "+m.combinedTimeCell(items)) +
				dimStyle.Render("    ") + counterBar(ci, cw, ce)
		}
	}
	if e := m.shownError(bands); e != "" {
		readout += "\n" + failStyle.Render(e)
	}

	// Red Abort button (counterpart of the green Build button): cancels every
	// running + queued build. Shown only while a build is in flight.
	if m.buildActive() {
		label := "✕ Abort all builds"
		if m.onAbort {
			b.WriteByte('\n')
			writeLine(&b, abortBtnFocusStyle.Render(label))
		} else {
			b.WriteByte('\n')
			writeLine(&b, abortBtnStyle.Render(label))
		}
	}

	enterHint := [2]string{"⏎", "view log"}
	if m.onAbort {
		enterHint = [2]string{"⏎", "abort all"}
	}
	body := b.String()
	focus := cursorLine(body)
	if m.onAbort {
		focus = lipgloss.Height(body)
	}
	return m.layout(head, body, readout+"\n"+hrule(m.width)+"\n"+helpBar(m.width,
		[2]string{"↑↓←→", "move"},
		enterHint,
		[2]string{"c", "cancel"},
		[2]string{"q", "quit"},
	), focus)
}

// shownError is the first error line of the failed build under the cursor, or
// else of the first that failed: the lines after it are mostly its consequences.
func (m model) shownError(bands [][]selColumn) string {
	var items []*item
	if idx, ok := m.focusedIdx(bands); ok {
		items = m.cellRunItems(idx)
	}
	for _, it := range append(items, m.run...) {
		if it.status != stFailed {
			continue
		}
		for _, l := range it.log {
			if classify(l) == clErr {
				return "✗ " + it.t.fullLabel() + ": " + strings.TrimSpace(l)
			}
		}
	}
	return ""
}

// lastLogLine returns the most recent non-empty line of an item's captured
// output (used to surface a docker build's current step live).
func lastLogLine(it *item) string {
	for i := len(it.log) - 1; i >= 0; i-- {
		if s := strings.TrimSpace(it.log[i]); s != "" {
			return s
		}
	}
	return ""
}

// dashGroupStatus folds the run state of every build cell in an OS column into
// one status (false when none of the column's cells are part of this run).
func (m model) dashGroupStatus(c selColumn) (status, bool) {
	var items []*item
	for _, idx := range c.items {
		items = append(items, m.cellRunItems(idx)...)
	}
	if len(items) == 0 {
		return 0, false
	}
	return combinedStatus(items), true
}

// renderDashBoxes lays out the dashboard grid with each OS group wrapped in a
// rounded box — the same look as the Build button — with the OS name as the box
// title and its per-arch build rows inside. The border (and title) are tinted by
// the group's combined status: running (blue), done (green), failed (red), so
// progress reads per-OS at a glance and each arch flips to a green ✓ on its own.
// Groups not part of the current run get a faint idle border.
func (m model) renderDashBoxes(cell func(idx int, focused bool) string) string {
	bands := m.selBands()
	var b strings.Builder
	for bi := 0; bi < m.compileBands() && bi < len(bands); bi++ {
		band := bands[bi]
		blocks := make([]string, 0, len(band))
		for ci, c := range band {
			var inner strings.Builder
			for ri, idx := range c.items {
				focused := bi == m.selBand && ci == m.selCol && ri == m.selRow
				inner.WriteString(cell(idx, focused))
				if ri < len(c.items)-1 {
					inner.WriteString("\n")
				}
			}
			var border lipgloss.TerminalColor = cBorder
			title := faintStyle.Render(c.group)
			if st, ok := m.dashGroupStatus(c); ok {
				_, gs := m.glyphFor(st)
				border = gs.GetForeground()
				title = lipgloss.NewStyle().Bold(true).Foreground(border).Render(c.group)
			}
			box := lipgloss.NewStyle().
				Border(lipgloss.RoundedBorder()).BorderForeground(border).
				Padding(0, 1).Render(title + "\n" + inner.String())
			if ci < len(band)-1 {
				box = lipgloss.NewStyle().MarginRight(1).Render(box)
			}
			blocks = append(blocks, box)
		}
		writeLine(&b, lipgloss.JoinHorizontal(lipgloss.Top, blocks...))
	}
	return b.String()
}

// combinedTimeCell summarises elapsed time across a cell's builds.
func (m model) combinedTimeCell(items []*item) string {
	for _, it := range items {
		if it.status == stBuilding {
			return formatDur(time.Since(it.start)) + " …"
		}
	}
	allQueued := true
	var total time.Duration
	any := false
	for _, it := range items {
		if it.status == stQueued {
			continue
		}
		allQueued = false
		if !it.start.IsZero() && !it.end.IsZero() {
			total += it.end.Sub(it.start)
			any = true
		}
	}
	switch {
	case allQueued:
		return "queued"
	case any:
		return formatDur(total)
	default:
		return ""
	}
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

// ── view helpers ─────────────────────────────────────────────────────────────

func (m model) glyph(it *item) (string, lipgloss.Style) { return m.glyphFor(it.status) }

func (m model) glyphFor(st status) (string, lipgloss.Style) {
	switch st {
	case stBuilding:
		return spinnerFrames[m.spinPos], lipgloss.NewStyle().Foreground(cRun)
	case stDone:
		return "✓", lipgloss.NewStyle().Foreground(cOK)
	case stFailed:
		return "✗", lipgloss.NewStyle().Foreground(cFail)
	case stCancelled:
		return "⊘", lipgloss.NewStyle().Foreground(cCancel)
	case stSkipped:
		return "↷", faintStyle
	default:
		return "◌", dimStyle
	}
}

func (m model) timeCell(it *item) string {
	switch it.status {
	case stBuilding:
		return formatDur(time.Since(it.start)) + " …"
	case stQueued:
		return "queued"
	case stSkipped:
		return "skipped"
	default:
		return formatDur(it.end.Sub(it.start))
	}
}
