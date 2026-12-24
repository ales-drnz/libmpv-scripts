// Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
// All rights reserved.
// Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

// The state of the interface, its messages, and which screen gets a key or draws.

package main

import (
	"os/exec"
	"strings"
	"time"

	tea "github.com/charmbracelet/bubbletea"
)

type status int

const (
	stQueued status = iota
	stBuilding
	stDone
	stFailed
	stCancelled
	stSkipped // auto-skipped after an earlier failure
)

type item struct {
	t         Target
	status    status
	start     time.Time
	end       time.Time
	code      int
	log       []string
	cnt       counters  // live info/warn/error tally from the log
	cmd       *exec.Cmd // the running process, for cancel
	cancelled bool
	step      int   // the last of buildSteps it has reached, 0 for none
	slice     int   // the slice of an Apple build, 0 when there is one
	size      int64 // of the library it wrote
}

// cancel kills a running build's whole process group.
func cancel(it *item) {
	if it.cmd != nil {
		killGroup(it.cmd)
	}
}

type screen int

const (
	scSelect screen = iota
	scTools
	scDocker
	scDash
	scLog
	scSettings
	scDeps
	scVerify
	scUpdateCacert
	scQuit // not a screen: leaving the program
)

type tickMsg struct{}

type model struct {
	targets []Target
	ctx     *buildCtx
	sub     chan tea.Msg

	screen screen
	width  int
	height int

	// a line for the user until the next key, and the key that has to be
	// pressed again (see again)
	notice          string
	armed, wasArmed string
	keysOn          bool // the list of the keys is open

	// Build tab
	cur      int          // the target under the cursor, into targets
	selected map[int]bool // by index into targets
	emsdk    bool         // the compiler of the web is installed

	// Tools tab
	toolCur int

	// dashboard
	run     []*item // the chosen build queue, in order
	queue   []int   // indices into run not yet started
	running int     // index into run currently building, or -1
	runCur  int     // the build under the cursor
	follow  bool    // the cursor goes with the running build
	runFrom screen  // the tab the run was started from
	spinPos int

	// log screen
	logIdx    int
	logScroll int
	logFollow bool
	logReturn screen // screen to go back to when leaving the log (dash or verify)
	logFilter string // when set, the log shows only this binary's verifier section

	// settings screen — all edits are staged here and only committed to the
	// persisted settings on an explicit "Save" in the leave dialog.
	settings   userSettings
	setEnabled map[string]bool // catalog item name → on (staged edit state)
	setTab     int             // 0 = decoders, 1 = filters, 2 = patches
	setRows    []setRow        // flattened (headers + items) for the active tab
	setCur     int             // cursor into setRows

	// unsaved-changes dialog (shown when leaving Settings with edits)
	confirmPending bool
	confirmDest    screen // where to go once the dialog is resolved
	confirmCur     int    // 0 save · 1 discard · 2 keep editing

	// dependencies screen
	depScroll int
	depVers   map[string]string // live versions parsed from _versions.sh

	// verify screen — the live binaries × phases matrix, fed by the verifier's
	// structured events (see verify_view.go).
	vbins                                  []*binVerify
	vbinIdx                                map[string]*binVerify
	vCursor                                int
	vPassed, vFailed, vWarned, vNA, vFound int
	vSummary                               bool
	vXaudit, vXauditMsg                    string

	// update-cacert screen — runs scripts/update_cacert.sh, streams its output
	// live, then shows the refreshed bundle's provenance (date / cert count /
	// size / path). See update_cacert_view.go.
	ucRunning bool
	ucLog     []string
	ucErr     error
	ucResult  cacertResult
	ucScroll  int

	// Docker tab — multi-stage image management. dockerCursor walks the rows;
	// dockerState is the per-stage on-disk status
	// (refreshed on entering the tab and after an action); dockerBusy names the
	// stage being deleted (or "all"), "" when idle.
	dockerCursor   int
	dockerState    map[string]dockerImageStatus
	dockerBusy     string
	dockerDaemonUp bool // cached on tab-enter so the render path never execs docker
	dockerChecking bool // a daemon/image query is in flight (drives the "checking…" spinner)
	dockerChecked  bool // at least one query has completed (so we never flash a stale state first)

	// clean-work-area dialog (shown when a build starts with cached work).
	cleanPending  bool
	cleanScanning bool
	cleanKeys     []string
	cleanCur      int
	cleanDir      string
	cleanEntries  []workEntry
	cleanTotal    int64

	// previously-skipped banner on the dashboard
	skipNote bool
}

func initialModel(ctx *buildCtx) model {
	us := loadSettings()
	m := model{
		targets:    menuTargets(),
		ctx:        ctx,
		sub:        make(chan tea.Msg, 256),
		screen:     scSelect,
		width:      80,
		height:     24,
		selected:   map[int]bool{},
		running:    -1,
		settings:   us,
		setEnabled: us.enabledSet(),
		emsdk:      hasEmsdk(),
	}
	if ctx != nil {
		m.depVers = readPinnedVersions(ctx.scriptsRoot)
	}
	m.rebuildSetRows()
	m.cur = m.buildable()[0]
	return m
}

func (m model) Init() tea.Cmd {
	return tea.Batch(tickCmd(), listen(m.sub))
}

// listen blocks for the next message produced by a build goroutine.
func listen(sub chan tea.Msg) tea.Cmd {
	return func() tea.Msg { return <-sub }
}

func tickCmd() tea.Cmd {
	return tea.Tick(120*time.Millisecond, func(time.Time) tea.Msg { return tickMsg{} })
}

func (m model) Update(msg tea.Msg) (tea.Model, tea.Cmd) {
	switch msg := msg.(type) {
	case tea.WindowSizeMsg:
		m.width, m.height = msg.Width, msg.Height
		if m.screen == scLog && m.logFollow {
			m.logScroll = m.maxScroll(m.run[m.logIdx])
		}
		return m, nil

	case tickMsg:
		m.spinPos = (m.spinPos + 1) % len(spinnerFrames)
		return m, tickCmd()

	case logLineMsg:
		if it := m.byKey(msg.key); it != nil {
			// Verify's structured events drive the matrix and are kept out of the
			// raw log; everything else is logged as usual.
			if it.t.Key == "verify" && strings.HasPrefix(msg.line, "@@V1@@") {
				m.applyVerifyEvent(msg.line)
				return m, listen(m.sub)
			}
			it.feed(msg.line)
			if m.screen == scLog && m.run[m.logIdx] == it && m.logFollow {
				m.logScroll = m.maxScroll(it)
			}
		}
		return m, listen(m.sub)

	case procDoneMsg:
		failed := false
		if it := m.byKey(msg.key); it != nil {
			it.end = time.Now()
			it.code = msg.code
			switch {
			case it.cancelled:
				it.status = stCancelled
			case msg.code == 0:
				it.status = stDone
				it.size = releaseSize(m.ctx, it)
			default:
				it.status = stFailed
				failed = true
			}
		}
		m.running = -1
		// Auto-skip: on a genuine failure, drop the rest of the queue so we
		// don't burn time on builds that the user will likely re-run after a
		// fix. Cancelled builds don't trigger it.
		if failed && m.settings.SkipOnFailure && len(m.queue) > 0 {
			for _, idx := range m.queue {
				m.run[idx].status = stSkipped
			}
			m.queue = nil
			m.skipNote = true
		}
		// Reclaim space: if enabled, drop an OS's work tree once it's fully built.
		if m.settings.CleanWorkAfterBuild {
			if done := m.byKey(msg.key); done != nil {
				m.maybeCleanOSWork(done)
			}
		}
		m.startNext() // launch the next queued build (mutates m)
		return m, listen(m.sub)

	case ucLineMsg:
		m.ucLog = append(m.ucLog, msg.line)
		// Follow the tail while the script is still running.
		m.ucScroll = maxInt(0, len(m.ucLog)-m.ucViewHeight())
		return m, listen(m.sub)

	case ucDoneMsg:
		m.ucRunning = false
		m.ucErr = msg.err
		m.ucResult = parseCacertResult(m.ucLog)
		return m, listen(m.sub)

	case dockerActionDoneMsg:
		m.dockerBusy = ""
		m.startDockerRefresh()
		return m, listen(m.sub)

	case dockerStateMsg:
		m.dockerDaemonUp = msg.up
		m.dockerState = msg.state
		m.dockerChecking = false
		m.dockerChecked = true
		return m, listen(m.sub)

	case cleanScanMsg:
		m.cleanScanning = false
		m.cleanEntries = msg.entries
		m.cleanTotal = msg.total
		return m, listen(m.sub)

	case tea.KeyMsg:
		return m.handleKey(msg)
	}
	return m, nil
}

func (m model) handleKey(msg tea.KeyMsg) (tea.Model, tea.Cmd) {
	k := msg.String()
	if k == "ctrl+c" {
		m.killAll()
		return m, tea.Quit
	}
	// The unsaved-changes dialog captures all keys while it is up.
	if m.confirmPending {
		return m.keyConfirm(k)
	}
	// The clean-work-area dialog likewise captures all keys.
	if m.cleanPending {
		return m.keyCleanConfirm(k)
	}
	m.wasArmed, m.armed, m.notice = m.armed, "", ""
	if m.keysOn {
		m.keysOn = false
		return m, nil
	}
	if k == "?" {
		m.keysOn = true
		return m, nil
	}
	if m.idle() {
		if dest, ok := m.tabKey(k); ok {
			return m.leaveTo(dest)
		}
	}
	if k == "q" && m.screen != scLog {
		if m.buildActive() && !m.again("q") {
			m.notice = "Press q again to stop the builds and quit"
			return m, nil
		}
		return m.leaveTo(scQuit)
	}
	switch m.screen {
	case scSelect:
		return m.keySelect(k)
	case scTools:
		return m.keyTools(k)
	case scDocker:
		return m.keyDocker(k)
	case scDash:
		return m.keyDash(k)
	case scLog:
		return m.keyLog(k)
	case scSettings:
		return m.keySettings(k)
	case scDeps:
		return m.keyDeps(k)
	case scVerify:
		return m.keyVerify(k)
	case scUpdateCacert:
		return m.keyUpdateCacert(k)
	}
	return m, nil
}

func (m *model) byKey(key string) *item {
	for _, it := range m.run {
		if it.t.Key == key {
			return it
		}
	}
	return nil
}

// ── View ────────────────────────────────────────────────────────────────────

func (m model) View() string {
	if m.cleanPending {
		return m.viewCleanConfirm()
	}
	if m.keysOn {
		return m.viewKeys()
	}
	switch m.screen {
	case scSelect:
		return m.viewSelect()
	case scTools:
		return m.viewTools()
	case scDocker:
		return m.viewDocker()
	case scDash:
		return m.viewDash()
	case scLog:
		return m.viewLog()
	case scSettings:
		if m.confirmPending {
			return m.viewConfirm()
		}
		return m.viewSettings()
	case scDeps:
		return m.viewDeps()
	case scVerify:
		return m.viewVerify()
	case scUpdateCacert:
		return m.viewUpdateCacert()
	}
	return ""
}
