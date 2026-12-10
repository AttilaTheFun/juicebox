#!/bin/bash
# An A/B of builds over boots of a run script, alternating one boot each: ab.sh <run> <rounds> <name>=<applehost>,<iokitd>...
# (e.g. ab.sh tools/harness/runs/screens.sh 10 fix=/root/applehost.fix,/root/iokitd.base base=/root/applehost.base,/root/iokitd.base)
# Each build's applehost and iokitd are put in place (a rename, so a running process keeps its own) before its boot,
# and the installed ones are put back at the end. One line per boot in /root/ab.out: "<name> <ui-watch.sh's line>";
# a boot whose launchd ended leaves its last words in /root/ab-last-words-<name>-<round>.log.
H=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
A=/usr/local/libexec/darling/usr/libexec/darling/applehost
I=/usr/local/libexec/darling/usr/sbin/iokitd
put() { cp -p "$1" "$2.swap" && mv -f "$2.swap" "$2"; }
run=$1; rounds=$2; shift 2
cp -p "$A" "$A.ab-installed" && cp -p "$I" "$I.ab-installed" || exit 1
for r in $(seq 1 "$rounds"); do
	for pair in "$@"; do
		name=${pair%%=*}; files=${pair#*=}
		put "${files%%,*}" "$A"; put "${files#*,}" "$I"
		bash "$H/ui-watch.sh" "$run" 1 1 > /root/ab-run.log 2>&1
		echo "$name $(grep '^boot ' /root/ui-watch.out | tail -1)" >> /root/ab.out
		grep -q 'launchd ended' /root/ui-watch.out && cp /root/ui-watch/last-words-1.log "/root/ab-last-words-$name-$r.log" 2>/dev/null
	done
done
put "$A.ab-installed" "$A"; put "$I.ab-installed" "$I"
for pair in "$@"; do
	name=${pair%%=*}
	echo "$name: $(grep -c "^$name " /root/ab.out) boots, $(grep "^$name " /root/ab.out | grep -c 'launchd ended') with launchd ended" >> /root/ab.out
done
