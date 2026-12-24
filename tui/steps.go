// Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
// All rights reserved.
// Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

// The step a build is at, read from the lines its script prints.

package main

import (
	"fmt"
	"os"
	"path/filepath"
	"regexp"
	"strings"

	"github.com/charmbracelet/lipgloss"
)

// buildSteps are the parts of a library, in the order most scripts build them.
var buildSteps = []string{"zlib", "xz", "speexdsp", "libplacebo", "OpenSSL", "libsmb2", "libxml2", "FFmpeg", "mpv"}

var (
	ansiRe = regexp.MustCompile(`\x1b\[[0-9;?]*[A-Za-z]`)
	// stepRe: "▶ Building ffmpeg 9.0.3...", "▶ Extracting: zlib-1.4",
	// "✓ xz (arm64-v8a) ✓", "✓ openssl built".
	stepRe  = regexp.MustCompile(`^[▶✓] (?:Building |Build |Extracting: )?([A-Za-z0-9]+)[- ]`)
	sliceRe = regexp.MustCompile(`^▶ ═══ Slice: `)
)

// plainLine is a line of a build without its colors, and with what a carriage
// return wrote over left out.
func plainLine(s string) string {
	s = ansiRe.ReplaceAllString(strings.TrimRight(s, "\r"), "")
	if i := strings.LastIndexByte(s, '\r'); i >= 0 {
		s = s[i+1:]
	}
	return strings.ReplaceAll(s, "\t", "    ")
}

// feed adds a line to the log of a build, its counts and its step.
func (it *item) feed(raw string) {
	l := plainLine(raw)
	it.log = append(it.log, l)
	it.cnt.add(classify(l))
	if sliceRe.MatchString(l) { // Apple: every slice goes through the steps
		it.slice++
		it.step = 0
		return
	}
	if f := stepRe.FindStringSubmatch(l); f != nil {
		for i, s := range buildSteps {
			// A step never goes back: the order differs between the scripts.
			if strings.EqualFold(s, f[1]) && i+1 > it.step {
				it.step = i + 1
			}
		}
	}
}

// stateText is the state of a build in a few words.
func (it *item) stateText() string {
	switch {
	case it.status == stDone && it.size > 0:
		return "done, " + humanSize(it.size)
	case it.status != stBuilding:
		return statusWord(it.status)
	case strings.HasPrefix(it.t.Key, "docker-image-"):
		if l := dockerProgressLine(lastLogLine(it)); l != "" {
			return l
		}
	case it.step > 0:
		s := fmt.Sprintf("%s, %d of %d", buildSteps[it.step-1], it.step, len(buildSteps))
		if it.slice > 0 {
			s = fmt.Sprintf("%d: %s", it.slice, s)
		}
		return s
	}
	return "starting"
}

// stepBar is a thin bar of the steps of a build. It says how many are behind,
// not how much time is left.
func (it *item) stepBar(w int, c lipgloss.TerminalColor) []seg {
	done := 0
	switch {
	case it.status == stDone:
		done = w
	case it.step > 0:
		done = w * it.step / (len(buildSteps) + 1)
	}
	return []seg{
		{strings.Repeat("━", done), lipgloss.NewStyle().Foreground(c)},
		{strings.Repeat("━", w-done), lipgloss.NewStyle().Foreground(cBorder)},
	}
}

// releaseSize is the size of the library a build has just written, 0 for a
// target that writes none.
func releaseSize(ctx *buildCtx, it *item) int64 {
	if ctx == nil || !isOSGroup(it.t.Group) {
		return 0
	}
	name := it.t.Key
	if it.t.AppleOnly { // one framework, whatever its slices
		name = strings.ToLower(it.t.Group)
	}
	for _, ext := range []string{".so", ".dll", ".zip", ".xcframework.zip"} {
		fi, err := os.Stat(filepath.Join(ctx.scriptsRoot, "builds", "release", "libmpv_"+name+ext))
		if err == nil && !fi.ModTime().Before(it.start) {
			return fi.Size()
		}
	}
	return 0
}
