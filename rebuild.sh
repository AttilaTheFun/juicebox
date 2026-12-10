#!/bin/bash
# A fresh arm64 Linux lease to a working container-macOS environment: Darling and mtlvk built from AttilaTheFun's
# forks (install.sh, build-darling.sh), and Apple's root in <work>/root, side by side. Progress in ~/rebuild.log.
#   rebuild.sh [work directory, default ~/macos]
HERE=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
W=${1:-$HOME/macos}
date -u +%T > "$HOME/rebuild.log"
(
	# Darling and mtlvk from AttilaTheFun's forks at build-darling.sh's pins, with juicebox's changes in them, then
	# applehost (install.sh)
	bash "$HERE/install.sh" > "$HOME/install.log" 2>&1
	echo "darling done $(date -u +%T)" >> "$HOME/rebuild.log"
) &
(
	sleep 20 # (the two share apt: build-darling.sh first)
	bash "$HERE/make-root.sh" "$W" > "$HOME/root.log" 2>&1
	echo "root done $? $(date -u +%T)" >> "$HOME/rebuild.log"
) &
wait
echo "ALL DONE $(date -u +%T)" >> "$HOME/rebuild.log"
