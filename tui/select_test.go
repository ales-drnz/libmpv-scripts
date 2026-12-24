// Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
// All rights reserved.
// Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

package main

import (
	"slices"
	"testing"
)

// TestAvailabilityByHost locks the per-host feasibility matrix.
func TestAvailabilityByHost(t *testing.T) {
	saved, savedArch := hostOS, hostArch
	defer func() { hostOS, hostArch = saved, savedArch }()
	get := func(k string) Target { tg, _ := targetByKey(k); return tg }

	// The Linux build is native-only: only the host's arch is available.
	hostArch = "x86_64"
	if get("linux-aarch64").Available() {
		t.Error("linux-aarch64 must be unavailable on an x86_64 host")
	}

	hostOS = "windows"
	for _, k := range []string{"macos", "ios", "tvos", "manifest", "web"} { // Apple + bash scripts are off-limits
		if get(k).Available() {
			t.Errorf("%s must be unavailable on Windows", k)
		}
	}
	// Android (Docker) works on Windows too.
	for _, k := range []string{"windows-x86_64", "windows-arm64", "linux-x86_64", "verify", "android"} {
		if !get(k).Available() {
			t.Errorf("%s should be available on Windows", k)
		}
	}

	hostOS = "linux"
	if get("macos").Available() || get("ios").Available() || get("tvos").Available() {
		t.Error("Apple targets must be unavailable on Linux")
	}
	for _, k := range []string{"android", "manifest", "windows-x86_64", "linux-x86_64", "verify", "web"} {
		if !get(k).Available() {
			t.Errorf("%s should be available on Linux", k)
		}
	}

	hostOS = "darwin"
	for _, k := range []string{"macos", "ios", "tvos", "android", "manifest", "windows-x86_64", "linux-x86_64", "verify", "web"} {
		if !get(k).Available() {
			t.Errorf("%s should be available on macOS", k)
		}
	}
}

// keysOf is what a build of the selection would run.
func keysOf(m model) []string {
	_, keys := m.selection()
	return keys
}

// TestAWholePlatformIsOneBuild: every architecture of an Apple platform
// selected is its universal framework, not one build for each.
func TestAWholePlatformIsOneBuild(t *testing.T) {
	host := hostOS
	defer func() { hostOS = host }()
	hostOS = "darwin"
	m := newTestModel()
	m.focusKey("macos-arm64")
	m = press(m, " ")
	if got := keysOf(m); !slices.Equal(got, []string{"macos-arm64"}) {
		t.Errorf("one architecture builds %v", got)
	}
	m = press(m, "a")
	if got := keysOf(m); !slices.Equal(got, []string{"macos"}) {
		t.Errorf("both architectures build %v", got)
	}
	if m = press(m, "a"); len(keysOf(m)) != 0 {
		t.Errorf("a again leaves %v", keysOf(m))
	}
}

// TestAllSelectsWhatThisHostBuilds: A leaves out what needs another computer,
// and the web without its compiler.
func TestAllSelectsWhatThisHostBuilds(t *testing.T) {
	host, arch := hostOS, hostArch
	defer func() { hostOS, hostArch = host, arch }()
	hostOS, hostArch = "linux", "x86_64"
	m := newTestModel()
	m.emsdk = false
	want := []string{"android", "linux-x86_64", "windows", "tizen", "webos-armv7l", "ohos"}
	if m = press(m, "A"); !slices.Equal(keysOf(m), want) {
		t.Errorf("A builds %v, not %v", keysOf(m), want)
	}
	if m = press(m, "A"); len(keysOf(m)) != 0 {
		t.Errorf("A again leaves %v", keysOf(m))
	}
	m.emsdk = true
	if m = press(m, "A"); !slices.Contains(keysOf(m), "web") {
		t.Errorf("with the emsdk A builds %v", keysOf(m))
	}
	m.focusKey("web")
	m.selected, m.emsdk = map[int]bool{}, false
	if m = press(m, " "); !slices.Equal(keysOf(m), []string{"web"}) {
		t.Errorf("the web can still be selected: %v", keysOf(m))
	}
}

// TestAnUnavailableTargetIsNotSelected: Space and a leave it out, and the
// bottom of the screen says why.
func TestAnUnavailableTargetIsNotSelected(t *testing.T) {
	host, arch := hostOS, hostArch
	defer func() { hostOS, hostArch = host, arch }()
	hostOS, hostArch = "linux", "x86_64"
	m := newTestModel()
	m.focusKey("linux-aarch64")
	if m = press(m, " "); len(keysOf(m)) != 0 {
		t.Errorf("Space selected %v", keysOf(m))
	}
	if m = press(m, "a"); !slices.Equal(keysOf(m), []string{"linux-x86_64"}) {
		t.Errorf("a selected %v", keysOf(m))
	}
	if !viewHas(m, "needs an aarch64 host") {
		t.Errorf("no reason on screen:\n%s", m.View())
	}
}

// TestEnterWithNothingSelected says so, and starts nothing.
func TestEnterWithNothingSelected(t *testing.T) {
	m := pressKey(newTestModel(), enterKey)
	if m.screen != scSelect || !viewHas(m, "Nothing selected: Space") {
		t.Errorf("screen %d:\n%s", m.screen, m.View())
	}
}

// TestToolsOptions: Space and Enter switch an option.
func TestToolsOptions(t *testing.T) {
	m := press(newTestModel(), "2")
	before := m.settings.SkipOnFailure
	if m = press(m, " "); m.settings.SkipOnFailure == before {
		t.Error("Space did not switch the first option")
	}
	m = pressKey(m, downKey)
	before = m.settings.CleanWorkAfterBuild
	if m = pressKey(m, enterKey); m.settings.CleanWorkAfterBuild == before {
		t.Error("Enter did not switch the second option")
	}
}
