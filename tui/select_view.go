// Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
// All rights reserved.
// Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

// How the selector is drawn.

package main

import (
	"fmt"
	"strings"

	"github.com/charmbracelet/lipgloss"
)

func (m model) viewSelect() string {
	var b strings.Builder
	focus := -1
	if m.onTabs {
		focus = m.tabCur
	}
	writeLine(&b, renderHeader(0, focus, m.width, false))

	sel := m.selectedCount()

	// build sub-tab strip (Compile | Tools) — red active tab, like Settings.
	bfocus := -1
	if m.onBuildTabs {
		bfocus = m.buildTab
	}
	writeLine(&b, m.renderBuildTabStrip(bfocus))
	head := b.String() + "\n"
	b.Reset()

	cursorInGrid := !m.onBuild && !m.onTabs && !m.onAllBin && !m.onSkip && !m.onCleanWork && !m.onBuildTabs

	okRow := lipgloss.NewStyle().Foreground(cOK)
	row := func(idx int, focused bool) string {
		t := m.targets[idx]
		avail := t.Available()

		// Action cells (run buttons, not checkboxes): the label on the left, a
		// dim one-line description on the right — like the "All binaries" row and
		// the Settings rows.
		if m.isAction(idx) {
			const actLabelW = 11
			if focused {
				line := "▷ " + padTrunc(t.Label, actLabelW) + t.Desc
				return hiStyle.Render(padTrunc(line, maxInt(1, m.width-2)))
			}
			label, descW := "  "+padTrunc(t.Label, actLabelW), maxInt(1, m.width-actLabelW-4)
			if !avail {
				return dimStyle.Render(label + truncate(t.Desc, descW))
			}
			return lipgloss.NewStyle().Foreground(cAccent2).Render(label) +
				dimStyle.Render(truncate(t.Desc, descW))
		}

		checked := m.cellChecked(idx)
		covered := m.cellCovered(idx)
		check := boxOff
		switch {
		case !avail:
			check = boxNA
		case checked:
			check = boxOn
		}
		var line string
		if focused {
			line = padTrunc("▷ "+check+" "+t.Label, gridRowW)
		} else {
			line = "  " + padTrunc(check+" "+t.Label, gridCellW)
		}
		switch {
		case focused:
			return hiStyle.Render(line)
		case !avail:
			return dimStyle.Render(line)
		case covered:
			return faintStyle.Render(line) // selected but covered → opaque, locked
		case checked:
			return okRow.Render(line)
		default:
			return line
		}
	}
	if m.buildTab == 0 {
		// ── Compile: All binaries + the OS grid + Build button ──
		abCheck := boxOff
		if m.allBinaries {
			abCheck = boxOn
		}
		switch {
		case m.onAllBin:
			writeLine(&b, hiStyle.Render(padTrunc("▷ "+abCheck+" All binaries  — every available target", maxInt(1, m.width-2))))
			b.WriteByte('\n')
		case m.allBinaries:
			writeLine(&b, okStyle.Bold(true).Render("  "+abCheck+" All binaries"), dimStyle.Render("  — every available target"))
			b.WriteByte('\n')
		default:
			writeLine(&b, "  ", abCheck, " All binaries", dimStyle.Render("  — every available target"))
			b.WriteByte('\n')
		}
		b.WriteString(m.renderBandRange(row, cursorInGrid, 0, m.compileBands(), true))

		label := fmt.Sprintf("Build (%d selected)", sel)
		switch {
		case m.onBuild:
			writeLine(&b, buildBtnFocusStyle.Render(label))
		case sel == 0:
			writeLine(&b, buildBtnDisabledStyle.Render(label))
		default:
			writeLine(&b, buildBtnStyle.Render(label))
		}
	} else if m.buildTab == 1 {
		// ── Tools: the two build options on top, then the one-shot actions ──
		optRow := func(focused, on bool, text string) string {
			box := boxOff
			if on {
				box = boxOn
			}
			label := box + " " + text
			switch {
			case focused:
				return hiStyle.Render(padTrunc("▷ "+label, maxInt(1, m.width-2))) + "\n"
			case on:
				return "  " + okStyle.Render(label) + "\n"
			default:
				return "  " + dimStyle.Render(label) + "\n"
			}
		}
		b.WriteString(optRow(m.onSkip, m.settings.SkipOnFailure, "Skip remaining builds on failure"))
		b.WriteString(optRow(m.onCleanWork, m.settings.CleanWorkAfterBuild, "Clean each OS's work folder after it builds"))
		b.WriteString("\n")
		b.WriteString(m.renderBandRange(row, cursorInGrid, m.compileBands(), m.compileBands()+1, false))
	} else {
		// ── Docker: multi-stage build-image management ──
		b.WriteString(m.renderDockerTab())
	}

	// The line over the help: why the target under the cursor cannot be built
	// here, or how many are selected, as the Build button can be out of view.
	note := ""
	if r := m.focusedUnavailReason(); r != "" {
		note = warnStyle.Render("⚠ " + r)
	} else if m.buildTab == 0 && sel > 0 {
		note = okStyle.Render(fmt.Sprintf("%d selected", sel))
	}
	var help string
	switch {
	case m.onTabs:
		help = helpBar(m.width,
			[2]string{"←→", "switch section"},
			[2]string{"↓", "down"},
			[2]string{"esc", "back"},
		)
	case m.onBuildTabs:
		help = helpBar(m.width,
			[2]string{"←→", "Compile/Tools/Docker"},
			[2]string{"↓", "into tab"},
			[2]string{"↑", "sections"},
			[2]string{"q", "quit"},
		)
	case m.buildTab == 2:
		act := "build"
		if m.dockerCursor < len(dockerImages()) && m.dockerState[dockerImages()[m.dockerCursor].stage].present {
			act = "delete"
		} else if m.dockerCursor >= len(dockerImages()) {
			act = "delete all"
		}
		help = helpBar(m.width,
			[2]string{"↑↓", "move"},
			[2]string{"⏎", act},
			[2]string{"esc", "tabs"},
			[2]string{"q", "quit"},
		)
	case m.onAllBin:
		help = helpBar(m.width,
			[2]string{"space", "toggle all"},
			[2]string{"↓", "targets"},
			[2]string{"↑", "tabs"},
			[2]string{"q", "quit"},
		)
	case m.onSkip:
		help = helpBar(m.width,
			[2]string{"space", "toggle skip-on-failure"},
			[2]string{"↑↓", "move"},
			[2]string{"q", "quit"},
		)
	case m.onCleanWork:
		help = helpBar(m.width,
			[2]string{"space", "toggle clean-work"},
			[2]string{"↑↓", "move"},
			[2]string{"q", "quit"},
		)
	default:
		space := "toggle / build"
		if idx, ok := m.focusedIdx(m.selBands()); ok && m.isAction(idx) {
			space = "run"
		}
		help = helpBar(m.width,
			[2]string{"↑↓←→", "move"},
			[2]string{"space", space},
			[2]string{"a", "all"},
			[2]string{"s/d", "settings/deps"},
			[2]string{"q", "quit"},
		)
	}
	body := b.String()
	focus = cursorLine(body)
	if m.onBuild || (m.buildTab == 2 && m.dockerCursor == len(dockerRowList())-1) {
		focus = lipgloss.Height(body) // the buttons have no mark: they are last
	}
	return m.layout(head, body, note+"\n"+hrule(m.width)+"\n"+help, focus)
}

// gridCellW / gridRowW are the fixed cell geometry shared by the selector and
// the build grid so the two layouts line up exactly.
const (
	gridCellW = 22            // label area inside a cell
	gridRowW  = 2 + gridCellW // leading marker + cell
	gridGap   = 3             // between two columns

	// dashRowW is the cell width inside the dashboard's per-OS boxes — narrower
	// than the selector cells so three boxed columns (Windows/Linux/Android) fit
	// an 80-column terminal with their rounded borders + padding, while still
	// holding the longest label ("▷ ✓ all (universal)").
	dashRowW = 20
)

// renderBuildTabStrip renders the Compile/Tools sub-tab strip (red active tab,
// same styling as the Settings sub-tabs). focus is the tab under the cursor
// (-1 when the cursor isn't on the strip).
func (m model) renderBuildTabStrip(focus int) string {
	cells := make([]string, len(buildTabLabels))
	for i, name := range buildTabLabels {
		switch {
		case i == focus:
			cells[i] = tabFocusStyle.Render(name)
		case i == m.buildTab:
			cells[i] = subTabActiveStyle.Render(name)
		default:
			cells[i] = tabInactiveStyle.Render(name)
		}
	}
	return tabStrip(m.width, "", cells)
}

// renderBandRange lays out bands [lo, hi) of the grid — used to split the
// selector into the red "Compile" and "Tools" sections. showHeaders draws the
// per-column group header (suppressed for the single-column Tools band, where
// the red section header already names it).
func (m model) renderBandRange(cell func(idx int, focused bool) string, cursorInGrid bool, lo, hi int, showHeaders bool) string {
	bands := m.selBands()
	var b strings.Builder
	for bi := lo; bi < hi && bi < len(bands); bi++ {
		band := bands[bi]
		blocks := make([]string, 0, len(band))
		for ci, c := range band {
			var cb strings.Builder
			if showHeaders {
				writeLine(&cb, hdrStyle.Render(padTrunc(c.group, gridRowW)))
			}
			for ri, idx := range c.items {
				focused := cursorInGrid && bi == m.selBand && ci == m.selCol && ri == m.selRow
				writeLine(&cb, cell(idx, focused))
			}
			block := strings.TrimRight(cb.String(), "\n")
			if ci < len(band)-1 {
				block = lipgloss.NewStyle().MarginRight(gridGap).Render(block)
			}
			blocks = append(blocks, block)
		}
		writeLine(&b, lipgloss.JoinHorizontal(lipgloss.Top, blocks...))
		b.WriteByte('\n')
	}
	return b.String()
}
