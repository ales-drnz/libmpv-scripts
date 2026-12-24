// Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
// All rights reserved.
// Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

// ./build _preview: one screen on stdout, without a terminal.

package main

import (
	"fmt"
	"os"
	"sort"
	"strings"
	"time"

	"github.com/charmbracelet/lipgloss"
	"github.com/muesli/termenv"
)

// preview renders one scene once to stdout, without a terminal: to see a
// layout, or for the pictures of the README. size is "<width>x<height>".
func preview(which, size string) error {
	scene, ok := scenes[which]
	if !ok {
		names := make([]string, 0, len(scenes))
		for n := range scenes {
			names = append(names, n)
		}
		sort.Strings(names)
		return fmt.Errorf("no scene %q: %s", which, strings.Join(names, ", "))
	}
	w, h := 120, 40
	if size != "" {
		if _, err := fmt.Sscanf(size, "%dx%d", &w, &h); err != nil {
			return fmt.Errorf("size %q is not <width>x<height>", size)
		}
	}
	m := previewModel(w, h)
	if ctx, err := newBuildCtx(); err == nil {
		m.ctx = ctx
	}
	if os.Getenv("CLICOLOR_FORCE") == "1" {
		// Every color as it is in the palette: without a terminal lipgloss
		// takes 16 at most.
		lipgloss.SetColorProfile(termenv.TrueColor)
	}
	scene(&m)
	fmt.Println(m.View())
	return nil
}

// previewModel is the model a scene starts from.
func previewModel(w, h int) model {
	m := model{
		targets:    menuTargets(),
		width:      w,
		height:     h,
		selected:   map[int]bool{},
		running:    -1,
		settings:   defaultSettings(),
		setEnabled: defaultSettings().enabledSet(),
		depVers:    readPinnedVersions(".."),
	}
	if ctx, err := newBuildCtx(); err == nil {
		m.depVers = readPinnedVersions(ctx.scriptsRoot)
	}
	m.rebuildSetRows()
	m.setCur = m.firstSelectableRow()
	m.cur = m.buildable()[0]
	return m
}

// pick selects targets by key.
func (m *model) pick(keys ...string) {
	for i, t := range m.targets {
		for _, k := range keys {
			if t.Key == k {
				m.selected[i] = true
			}
		}
	}
}

// scenes are the states a preview can draw. screens_test.go draws each one at
// several sizes.
var scenes map[string]func(m *model)

func init() { // not an initialiser: some scenes start from another
	scenes = map[string]func(m *model){
		"build": func(m *model) {
			m.pick("linux-x86_64", "windows-x86_64", "android-arm64-v8a")
			m.focusKey("android-armeabi-v7a")
		},
		"build-none": func(m *model) {},
		"build-all": func(m *model) {
			for _, i := range m.buildable() {
				m.selected[i] = true
			}
			m.focusKey("tizen-x86_64")
		},
		"build-windows": func(m *model) { hostOS = "windows" }, // on a Windows host
		"build-mac":     func(m *model) { hostOS = "darwin"; m.pick("macos-arm64", "macos-x86_64") },
		"build-not-here": func(m *model) {
			m.focusKey("linux-aarch64")
		},
		"tools": func(m *model) { m.screen = scTools; m.toolCur = 4 },
		"keys":  func(m *model) { m.keysOn = true },
		"dash": func(m *model) {
			for _, t := range expandPreview([]string{"android-arm64-v8a", "linux-x86_64", "windows-x86_64"}) {
				m.run = append(m.run, &item{t: t})
			}
			it := m.run[0]
			it.feed("✓ mpv (arm64-v8a) ✓")
			it.status, it.start, it.end, it.size = stDone, time.Now().Add(-760*time.Second), time.Now().Add(-328*time.Second), 7_213_056
			it = m.run[1]
			it.status, it.start = stBuilding, time.Now().Add(-328*time.Second)
			for _, l := range []string{
				"✓ libsmb2 ✓", "✓ libxml2 ✓", "▶ Building ffmpeg 9.0.3...",
				"libavcodec/aacdec.c:112: warning: unused variable 'i'",
			} {
				it.feed(l)
			}
			for _, f := range []string{"asfdec_f", "avio", "aviobuf", "dashdec", "demux", "flacdec", "hls", "http", "icecast", "id3v2", "isom", "matroskadec", "mov", "mp3dec", "network", "oggdec", "options", "rtsp", "tls", "wavdec"} {
				it.feed("CC	libavformat/" + f + ".o")
			}
			m.running, m.runCur, m.follow = 1, 1, true
			m.screen = scDash
		},
		"dash-all": func(m *model) { // more builds than rows
			for _, t := range expandPreview([]string{"docker-image-android", "android-arm64-v8a", "android-armeabi-v7a", "android-x86_64", "linux-x86_64", "windows-x86_64", "windows-arm64", "tizen-armv7l", "tizen-x86_64", "webos-armv7l", "ohos-arm64-v8a", "ohos-x86_64", "web"}) {
				m.run = append(m.run, &item{t: t})
			}
			it := m.run[0]
			it.status, it.start = stBuilding, time.Now().Add(-40*time.Second)
			it.feed("#7 12.5 Get:42 http://archive.ubuntu.com/ubuntu focal/main amd64 gcc-10 amd64 10.5.0 [52.3 MB]")
			m.running, m.screen = 0, scDash
		},
		"dash-apple": func(m *model) {
			m.run = []*item{{t: expandPreview([]string{"ios"})[0], status: stBuilding, start: time.Now().Add(-90 * time.Minute)}}
			m.run[0].feed("▶ ═══ Slice: iphoneos / arm64 ═══")
			m.run[0].feed("▶ ═══ Slice: iphonesimulator / arm64 ═══")
			m.run[0].feed("▶ Building libplacebo 7.387.0 (iphonesimulator)...")
			m.running, m.screen = 0, scDash
		},
		"settings": func(m *model) {
			m.screen = scSettings
		},
		"settings-filters": func(m *model) {
			m.screen = scSettings
			m.setTab = 1
			m.rebuildSetRows()
			m.setCur = m.firstSelectableRow()
		},
		"settings-patches": func(m *model) {
			m.screen = scSettings
			m.setTab = 2
			m.rebuildSetRows()
			m.setCur = m.firstSelectableRow()
		},
		"confirm": func(m *model) {
			m.screen = scSettings
			m.confirmPending = true
			m.confirmCur = 0
			m.rebuildSetRows()
		},
		"clean": func(m *model) {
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
		},
		"dash-failed": func(m *model) {
			for _, t := range expandPreview([]string{"docker-image-linux", "linux-x86_64", "android-arm64-v8a"}) {
				m.run = append(m.run, &item{t: t, status: stSkipped})
			}
			m.run[0].status = stDone
			it := m.run[1]
			it.status, it.start, it.end = stFailed, time.Now().Add(-200*time.Second), time.Now()
			for _, l := range []string{
				"▶ Building mpv 0.42.0...",
				"player/client.c:12: undefined reference to `foo'",
				"collect2: ld returned 1 exit status",
				"ninja: build stopped: subcommand failed.",
			} {
				it.feed(l)
			}
			m.runCur = 1
			m.skipNote = true
			m.screen = scDash
		},
		"log": func(m *model) {
			scenes["dash-failed"](m)
			for i := 0; i < 100; i++ {
				m.run[1].feed(fmt.Sprintf("[%d/100] a line of the compiler that is much wider than the narrow terminals of the tests: -I/usr/include -O2 -fPIC -DNDEBUG", i+1))
			}
			m.openLog(1, "", scDash)
		},
		"update-cacert": func(m *model) {
			m.screen = scUpdateCacert
			m.ucRunning = true
			for i := 0; i < 30; i++ {
				m.ucLog = append(m.ucLog, fmt.Sprintf("line %d of the script", i+1))
			}
		},
		"update-cacert-done": func(m *model) {
			scenes["update-cacert"](m)
			m.ucRunning = false
			m.ucResult = cacertResult{date: "2026-12-02", count: "121", size: "190 KB", dest: "/home/builder/libmpv-scripts/patches/ffmpeg/embed_cacert/cacert.pem"}
		},
		"verify-release": func(m *model) { // every binary of a release
			m.screen = scVerify
			for _, b := range []string{
				"android-arm64-v8a.so", "android-armeabi-v7a.so", "android-x86_64.so", "ios.xcframework.zip",
				"linux-aarch64.so", "linux-x86_64.so", "macos.xcframework.zip", "ohos-arm64-v8a.so", "ohos-x86_64.so",
				"tizen-armv7l.so", "tizen-x86_64.so", "tvos.xcframework.zip", "web.zip", "webos-armv7l.so",
				"windows-arm64.dll", "windows-x86_64.dll",
			} {
				n := "libmpv_" + b
				m.applyVerifyEvent("@@V1@@\tbin\t" + n + "\t" + strings.FieldsFunc(b, func(r rune) bool { return r == '-' || r == '.' })[0])
				for _, ph := range verifyPhaseOrder {
					m.applyVerifyEvent("@@V1@@\tcheck\t" + n + "\t" + ph.id + "\tpass\tok")
				}
				m.applyVerifyEvent("@@V1@@\tbindone\t" + n)
			}
			m.vCursor = 9
		},
		"deps": func(m *model) {
			m.screen = scDeps
		},
		"verify": func(m *model) {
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
		},
		"docker": func(m *model) {
			m.screen = scDocker
			m.dockerDaemonUp, m.dockerChecked = true, true
			m.dockerState = map[string]dockerImageStatus{
				"linux":   {present: true, size: "1.21GB"},
				"windows": {present: false},
				"android": {present: true, size: "612MB"},
				"verify":  {present: false},
			}
			m.dockerCursor = 1 // focus Windows (missing → build)
		},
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

// focusKey puts the cursor of the Build tab on a target.
func (m *model) focusKey(key string) {
	for i, t := range m.targets {
		if t.Key == key {
			m.cur = i
		}
	}
}
