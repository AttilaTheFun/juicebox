#!/bin/bash
# A fresh lease of the ios image to a working container-macOS environment (about 12 minutes): Darling rebuilt with its
# sources and macos/'s changes, and Apple's root in <work>/root, side by side. Progress in ~/rebuild.log.
#   rebuild.sh [work directory, default ~/macos]
HERE=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
W=${1:-$HOME/macos}
date -u +%T > "$HOME/rebuild.log"
(
	rm -f /usr/local/libexec/darling/.agent-sim-patched
	# Darling for arm64, as agent-sim builds it (its checkouts, its changes to them): agent-sim's own script, at the
	# commit this was last run against. What is here goes on top (install.sh).
	AGENT_SIM=${AGENT_SIM:-$HOME/agent-sim-pin}
	if [ ! -d "$AGENT_SIM/.git" ]; then
		git clone -q https://github.com/AttilaTheFun/agent-sim "$AGENT_SIM" && git -C "$AGENT_SIM" checkout -q f8081c0613c0aa3235790b4997beab29cfc1c7bd
	fi
	RUNTIME_BUILD=none DARLING_CHECK=0 "$AGENT_SIM/scripts/setup-arm64.sh" > "$HOME/setup.log" 2>&1
	bash "$HERE/install.sh" > "$HOME/install.log" 2>&1
	echo "darling done $(date -u +%T)" >> "$HOME/rebuild.log"
) &
(
	sleep 20 # (the two share apt: setup-arm64.sh first)
	bash "$HERE/make-root.sh" "$W" > "$HOME/root.log" 2>&1
	echo "root done $? $(date -u +%T)" >> "$HOME/rebuild.log"
) &
wait
echo "ALL DONE $(date -u +%T)" >> "$HOME/rebuild.log"
