// Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
// All rights reserved.
// Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

// ./build _preview: one screen on stdout, without a terminal.

package main

import (
	"fmt"
	"time"
)

// preview renders a single screen once to stdout — a non-interactive dev aid
// to eyeball layout without a TTY. `which` ∈ {select, dash, settings, deps}.
func preview(which string) {
	m := model{
		targets:    menuTargets(),
		width:      120,
		height:     40,
		selected:   map[int]bool{},
		running:    -1,
		settings:   defaultSettings(),
		setEnabled: defaultSettings().enabledSet(),
	}
	if ctx, err := newBuildCtx(); err == nil {
		m.ctx = ctx
		m.depVers = readPinnedVersions(ctx.scriptsRoot)
	}
	m.rebuildSetRows()
	m.setCur = m.firstSelectableRow()

	switch which {
	case "dash":
		for _, t := range expandPreview([]string{"macos", "linux-x86_64", "windows-x86_64", "android-arm64-v8a"}) {
			m.run = append(m.run, &item{t: t})
		}
		for i, t := range m.targets { // mark the matching grid cells selected
			if t.Key == "macos" || t.Key == "linux-x86_64" || t.Key == "windows-x86_64" || t.Key == "android-arm64-v8a" {
				m.selected[i] = true
			}
		}
		if len(m.run) >= 4 {
			m.run[0].status, m.run[0].start, m.run[0].end = stDone, time.Now().Add(-90*time.Second), time.Now().Add(-5*time.Second)
			m.run[0].cnt = counters{info: 42, warn: 3}
			m.run[1].status, m.run[1].start = stBuilding, time.Now().Add(-30*time.Second)
			m.run[1].cnt = counters{info: 18, warn: 1, errs: 0}
			m.running = 1
			m.run[2].status = stQueued
			m.run[3].status = stQueued
		}
		m.screen = scDash
		m.focusFirstRunCell()
		fmt.Println(m.viewDash())
	case "settings":
		m.screen = scSettings
		fmt.Println(m.viewSettings())
	case "settings-filters":
		m.screen = scSettings
		m.setTab = 1
		m.rebuildSetRows()
		m.setCur = m.firstSelectableRow()
		fmt.Println(m.viewSettings())
	case "settings-patches":
		m.screen = scSettings
		m.setTab = 2
		m.rebuildSetRows()
		m.setCur = m.firstSelectableRow()
		fmt.Println(m.viewSettings())
	case "settings-strip":
		m.screen = scSettings
		m.onSetTabs = true
		m.rebuildSetRows()
		fmt.Println(m.viewSettings())
	case "settings-header":
		m.screen = scSettings
		m = m.enterHeaderTabs()
		m.rebuildSetRows()
		fmt.Println(m.viewSettings())
	case "confirm":
		m.screen = scSettings
		m.confirmPending = true
		m.confirmCur = 0
		m.rebuildSetRows()
		fmt.Println(m.viewConfirm())
	case "clean":
		m.cleanPending = true
		m.cleanCur = 0
		if m.ctx != nil {
			m.cleanDir = workCacheDir(m.ctx)
		} else {
			m.cleanDir = "builds/work"
		}
		m.cleanEntries = []workEntry{
			{name: "macOS", size: 2_400_000_000},
			{name: "Linux", size: 1_800_000_000},
			{name: "Android", size: 1_200_000_000},
			{name: "Windows", size: 900_000_000},
		}
		m.cleanTotal = 6_300_000_000
		fmt.Println(m.viewCleanConfirm())
	case "deps":
		m.screen = scDeps
		fmt.Println(m.viewDeps())
	case "verify":
		m.screen = scVerify
		m.spinPos = 2
		// Drive the real event parser with a representative sequence so the
		// preview exercises the same path as a live run.
		evs := []string{
			"@@V1@@\tbin\tlibmpv_linux-x86_64.so\tlinux",
			"@@V1@@\tcheck\tlibmpv_linux-x86_64.so\tfmt\tpass\tformat/arch matches",
			"@@V1@@\tcheck\tlibmpv_linux-x86_64.so\texports\tpass\tmpv_* exports: 54/54",
			"@@V1@@\tcheck\tlibmpv_linux-x86_64.so\tpatches\tpass\tpatched props present (10)",
			"@@V1@@\tcheck\tlibmpv_linux-x86_64.so\tffmpeg\tpass\tffmpeg patches present (2)",
			"@@V1@@\tcheck\tlibmpv_linux-x86_64.so\tdecoders\tpass\taudio decoders present",
			"@@V1@@\tcheck\tlibmpv_linux-x86_64.so\tfilters\tpass\taudio filters present",
			"@@V1@@\tcheck\tlibmpv_linux-x86_64.so\tversions\tpass\tdep version manifest: 9/9 match",
			"@@V1@@\tcheck\tlibmpv_linux-x86_64.so\tl11\tpass\tL11 NEEDED allowlist: 12/12",
			"@@V1@@\tcheck\tlibmpv_linux-x86_64.so\tl12\tpass\tL12 UND resolvability ok",
			"@@V1@@\tcheck\tlibmpv_linux-x86_64.so\tl13\tpass\tL13 dlopen loads + props respond",
			"@@V1@@\tcheck\tlibmpv_linux-x86_64.so\tl14\tna\tstub detection is Android-only",
			"@@V1@@\tbindone\tlibmpv_linux-x86_64.so",
			"@@V1@@\tbin\tlibmpv_linux-aarch64.so\tlinux",
			"@@V1@@\tcheck\tlibmpv_linux-aarch64.so\tfmt\tpass\tformat/arch matches",
			"@@V1@@\tcheck\tlibmpv_linux-aarch64.so\texports\tpass\tmpv_* exports: 54/54",
			"@@V1@@\tcheck\tlibmpv_linux-aarch64.so\tpatches\tpass\tpatched props present (10)",
			"@@V1@@\tcheck\tlibmpv_linux-aarch64.so\tffmpeg\tpass\tffmpeg patches present (2)",
			"@@V1@@\tcheck\tlibmpv_linux-aarch64.so\tdecoders\tpass\taudio decoders present",
			"@@V1@@\tcheck\tlibmpv_linux-aarch64.so\tfilters\tpass\taudio filters present",
			"@@V1@@\tcheck\tlibmpv_linux-aarch64.so\tversions\tpass\tdep version manifest: 9/9 match",
			"@@V1@@\tcheck\tlibmpv_linux-aarch64.so\tl11\tpass\tL11 NEEDED allowlist: 12/12",
			"@@V1@@\tcheck\tlibmpv_linux-aarch64.so\tl12\tpass\tL12 UND resolvability ok",
			"@@V1@@\tcheck\tlibmpv_linux-aarch64.so\tl13\tpass\tL13 dlopen loads + props respond",
			"@@V1@@\tcheck\tlibmpv_linux-aarch64.so\tl14\tna\tstub detection is Android-only",
			"@@V1@@\tbindone\tlibmpv_linux-aarch64.so",
			"@@V1@@\tbin\tlibmpv_windows-x86_64.dll\twindows",
			"@@V1@@\tcheck\tlibmpv_windows-x86_64.dll\tfmt\tpass\tformat/arch matches",
			"@@V1@@\tcheck\tlibmpv_windows-x86_64.dll\texports\tpass\tmpv_* exports: 54/54",
			"@@V1@@\tcheck\tlibmpv_windows-x86_64.dll\tpatches\tfail\tmpv patch MISSING: waveform-data",
			"@@V1@@\tcheck\tlibmpv_windows-x86_64.dll\tffmpeg\tpass\tffmpeg patches present (2)",
			"@@V1@@\tcheck\tlibmpv_windows-x86_64.dll\tdecoders\tpass\taudio decoders present",
			"@@V1@@\tcheck\tlibmpv_windows-x86_64.dll\tfilters\twarn\t1 sampled filter missing",
			"@@V1@@\tcheck\tlibmpv_windows-x86_64.dll\tversions\tpass\tdep version manifest: 9/9 match",
			"@@V1@@\tcheck\tlibmpv_windows-x86_64.dll\tl11\tpass\tL11 NEEDED allowlist: 40/40",
			"@@V1@@\tcheck\tlibmpv_windows-x86_64.dll\tl12\tna\tnm/ELF-based; PE imports bound by the loader (see L13)",
			"@@V1@@\tcheck\tlibmpv_windows-x86_64.dll\tl13\tpass\tL13 LoadLibrary loads + props respond",
			"@@V1@@\tcheck\tlibmpv_windows-x86_64.dll\tl14\tna\tstub detection is Android-only",
			"@@V1@@\tbindone\tlibmpv_windows-x86_64.dll",
			"@@V1@@\tbin\tlibmpv_macos.xcframework.zip\tmacos",
			"@@V1@@\tcheck\tlibmpv_macos.xcframework.zip\tfmt\tpass\tformat/arch matches",
			"@@V1@@\tcheck\tlibmpv_macos.xcframework.zip\texports\tpass\tmpv_* exports: 54/54",
			"@@V1@@\tcheck\tlibmpv_macos.xcframework.zip\tpatches\tpass\tpatched props present (10)",
			"@@V1@@\tcheck\tlibmpv_macos.xcframework.zip\tffmpeg\tpass\tffmpeg patches present (2)",
			"@@V1@@\tcheck\tlibmpv_macos.xcframework.zip\tdecoders\tpass\taudio decoders present",
			"@@V1@@\tcheck\tlibmpv_macos.xcframework.zip\tfilters\tpass\taudio filters present",
			"@@V1@@\tcheck\tlibmpv_macos.xcframework.zip\tversions\tpass\tdep version manifest: 9/9 match",
			"@@V1@@\tcheck\tlibmpv_macos.xcframework.zip\tl11\tpass\tL11 NEEDED allowlist: 14/14",
			"@@V1@@\tcheck\tlibmpv_macos.xcframework.zip\tl12\tna\tnm/ELF-based; Mach-O binds resolved by dyld",
			"@@V1@@\tcheck\tlibmpv_macos.xcframework.zip\tl13\tna\tneeds Apple dyld/Xcode; exercised by local flutter test",
			"@@V1@@\tcheck\tlibmpv_macos.xcframework.zip\tl14\tna\tstub detection is Android-only",
			"@@V1@@\tbindone\tlibmpv_macos.xcframework.zip",
			"@@V1@@\txaudit\tpass\tAPI surface identical across 9 binaries (hash a1b2c3d4e5f6)",
			"@@V1@@\tsummary\t41\t1\t2\t6\t4",
		}
		for _, e := range evs {
			m.applyVerifyEvent(e)
		}
		m.vCursor = 2
		fmt.Println(m.viewVerify())
	case "select-docker":
		m.buildTab = 2
		m.dockerDaemonUp = true
		m.dockerState = map[string]dockerImageStatus{
			"linux":   {present: true, size: "1.21GB"},
			"windows": {present: false},
			"android": {present: true, size: "612MB"},
			"verify":  {present: false},
		}
		m.dockerCursor = 1 // focus Windows (missing → build)
		fmt.Println(m.viewSelect())
	case "select-tabs":
		m.onTabs, m.tabCur = true, 1 // Settings tab focused
		for i, t := range m.targets {
			if t.Key == "macos" || t.Key == "linux-x86_64" || t.Key == "verify" {
				m.selected[i] = true
			}
		}
		fmt.Println(m.viewSelect())
	case "select-groupall":
		for i, t := range m.targets {
			if t.Key == "windows" || t.Key == "linux-x86_64" {
				m.selected[i] = true
			}
		}
		m.selBand, m.selCol, m.selRow = 1, 1, 0 // cursor on Linux x86_64
		fmt.Println(m.viewSelect())
	case "select-allbin":
		m.allBinaries = true
		m.selBand, m.selCol, m.selRow = 1, 0, 0
		fmt.Println(m.viewSelect())
	case "select-tools":
		m.buildTab = 1
		m.selBand, m.selCol, m.selRow = compileBands, 0, 2 // focus Verify
		fmt.Println(m.viewSelect())
	case "select-build":
		m.onBuild = true // cursor on the Build button
		for i, t := range m.targets {
			if t.Key == "macos" || t.Key == "linux-x86_64" {
				m.selected[i] = true
			}
		}
		fmt.Println(m.viewSelect())
	case "select-windows":
		hostOS = "windows"                      // simulate a Windows host
		m.selBand, m.selCol, m.selRow = 0, 0, 0 // cursor on macOS arm64 (disabled)
		fmt.Println(m.viewSelect())
	default:
		m.selBand, m.selCol, m.selRow = 0, 1, 1 // iOS / simulator focused
		for i, t := range m.targets {
			if t.Key == "macos" || t.Key == "linux-x86_64" || t.Key == "verify" {
				m.selected[i] = true
			}
		}
		fmt.Println(m.viewSelect())
	}
}

// expandPreview is a best-effort expand for the preview dashboard that never
// touches Docker (so it works without a daemon).
func expandPreview(keys []string) []Target {
	var out []Target
	for _, k := range keys {
		if t, ok := targetByKey(k); ok {
			out = append(out, t)
		}
	}
	return out
}
