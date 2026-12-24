// Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
// All rights reserved.
// Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

// Command libmpv-tui is an interactive terminal dashboard for the libmpv
// build system. It orchestrates the existing `make` targets — selecting
// which OS/arch to build, showing live progress (spinner, running timer,
// final durations), letting you drill into each build's live log, cancel a
// running build, and finally validate the binaries.
//
// It is a thin front-end: every action shells out to `make <target>`; the
// build logic stays in the scripts. Cross-platform (macOS / Linux / Windows)
// — Apple targets are auto-disabled when the host is not macOS.
package main

import (
	"fmt"
	"os"

	tea "github.com/charmbracelet/bubbletea"
)

func main() {
	args := os.Args[1:]

	// help / list don't need a resolved build context.
	if len(args) > 0 {
		switch args[0] {
		case "help", "-h", "--help":
			printUsage()
			return
		case "list":
			printList()
			return
		case "_preview": // hidden: render a screen to stdout (dev aid, no TTY)
			which, size := "select", ""
			if len(args) > 1 {
				which = args[1]
			}
			if len(args) > 2 {
				size = args[2]
			}
			if err := preview(which, size); err != nil {
				fmt.Fprintln(os.Stderr, "error:", err)
				os.Exit(1)
			}
			return
		}
	}

	ctx, err := newBuildCtx()
	if err != nil {
		fmt.Fprintln(os.Stderr, "error:", err)
		os.Exit(1)
	}

	// Hidden Go steps (kSelf targets re-exec the orchestrator with these).
	if len(args) > 0 && args[0] == "_updatecacert" {
		if err := runUpdateCacert(ctx, func(l string) { fmt.Println(l) }); err != nil {
			fmt.Fprintln(os.Stderr, "error:", err)
			os.Exit(1)
		}
		return
	}
	if len(args) > 0 && args[0] == "_dockerstart" {
		if err := ensureDockerRunning(func(l string) { fmt.Println(l) }); err != nil {
			fmt.Fprintln(os.Stderr, "error:", err)
			os.Exit(1)
		}
		return
	}

	// No args (or `menu`) → interactive dashboard. Otherwise headless CLI.
	if len(args) == 0 || args[0] == "menu" {
		p := tea.NewProgram(initialModel(ctx), tea.WithAltScreen())
		if _, err := p.Run(); err != nil {
			fmt.Fprintln(os.Stderr, "error:", err)
			os.Exit(1)
		}
		return
	}
	os.Exit(runCLI(args, ctx))
}
