// Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
// All rights reserved.
// Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

package main

import (
	"strings"
	"testing"
	"time"
)

// TestTheStepOfABuild reads the lines the scripts print.
func TestTheStepOfABuild(t *testing.T) {
	it := &item{t: Target{Key: "android-arm64-v8a", Group: "Android", Label: "arm64-v8a"}, status: stBuilding}
	if got := it.stateText(); got != "starting" {
		t.Errorf("before the first line: %q", got)
	}
	for _, c := range [][2]string{
		{"\x1b[0;36m▶ Extracting: zlib-1.4\x1b[0m", "zlib, 1 of 9"},
		{"✓ xz (arm64-v8a) ✓", "xz, 2 of 9"},
		{"▶ Build openssl 4.1.1 (target=android-arm64)...", "OpenSSL, 5 of 9"},
		{"▶ Building ffmpeg 9.0.3 (arm64-v8a)...", "FFmpeg, 8 of 9"},
		{"CC libavformat/mov.o", "FFmpeg, 8 of 9"},
		{"▶ Building libplacebo 7.387.0 (arm64-v8a)...", "FFmpeg, 8 of 9"}, // Android builds it later
		{"▶ mpv 0.42.0 (arm64-v8a) [shared]...", "mpv, 9 of 9"},
	} {
		if it.feed(c[0]); it.stateText() != c[1] {
			t.Errorf("after %q: %q, not %q", c[0], it.stateText(), c[1])
		}
	}
	it.feed("▶ ═══ Slice: iphonesimulator / arm64 ═══")
	it.feed("✓ zlib ✓")
	if got := it.stateText(); got != "1: zlib, 1 of 9" {
		t.Errorf("in a slice: %q", got)
	}
}

// TestTheLogHasNoEscapes: the colors and the tabs of a compiler moved the rest
// of the line, and a progress line kept all its versions.
func TestTheLogHasNoEscapes(t *testing.T) {
	it := &item{}
	it.feed("\x1b[1mmain.c:\x1b[0m\x1b[31m error:\x1b[0m no\tsuch file")
	it.feed(" 10%\r 50%\r100%\r")
	if it.log[0] != "main.c: error: no    such file" || it.log[1] != "100%" {
		t.Errorf("%q", it.log)
	}
	if it.cnt.errs != 1 {
		t.Errorf("%d errors", it.cnt.errs)
	}
}

// TestTheCursorFollowsTheBuild until it is moved off it.
func TestTheCursorFollowsTheBuild(t *testing.T) {
	m := running()
	if m = press(m, "k"); m.follow || m.runCur != 0 {
		t.Errorf("up: follow %v, row %d", m.follow, m.runCur)
	}
	if m = press(m, "j"); !m.follow || m.runCur != 1 {
		t.Errorf("back on the build: follow %v, row %d", m.follow, m.runCur)
	}
}

// TestTheRunShowsTheEndOfTheLog of the build under the cursor.
func TestTheRunShowsTheEndOfTheLog(t *testing.T) {
	m := running()
	if !viewHas(m, "libavformat/wavdec.o") {
		t.Errorf("no last line:\n%s", m.View())
	}
	m.run[1].feed("CC libavformat/webvttdec.o")
	if !viewHas(m, "webvttdec.o") {
		t.Error("a new line does not show")
	}
	if m = press(m, "k"); viewHas(m, "webvttdec.o") {
		t.Error("the log of a build shows under another")
	}
}

// TestAKeyOnAnEmptyRun does not panic.
func TestAKeyOnAnEmptyRun(t *testing.T) {
	for _, k := range []string{"j", "k", "c", "x", " "} {
		m := newTestModel()
		m.screen = scDash
		_ = press(m, k).View()
	}
}

// TestTheTimeOfARun is from the first start to the last end.
func TestTheTimeOfARun(t *testing.T) {
	m := previewModel(80, 24)
	at := time.Now().Add(-time.Hour)
	m.run = []*item{
		{status: stDone, start: at, end: at.Add(2 * time.Minute)},
		{status: stDone, start: at.Add(2 * time.Minute), end: at.Add(5 * time.Minute)},
	}
	if got := m.runTitle(60); !strings.Contains(got, "5m 00s") || !strings.Contains(got, "2 of 2 done") {
		t.Errorf("%q", got)
	}
}

// The dashboard draws the running build again at every line of its log.
func TestARunningBuildDoesNotReadItsWholeLog(t *testing.T) {
	it := &item{status: stBuilding}
	for range 12000 {
		it.log = append(it.log, "[ 41%] CC libavcodec/some_long_file_name_of_a_decoder.o")
	}
	start := time.Now()
	for range 100 {
		if got := it.firstError(); got != "" {
			t.Fatalf("a running build has the error %q", got)
		}
	}
	if took := time.Since(start); took > 500*time.Millisecond {
		t.Errorf("100 lines took %v to draw", took)
	}
}
