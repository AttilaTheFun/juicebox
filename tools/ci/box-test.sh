#!/bin/bash
# box-test.sh (Linux side, root, in a CI job or a leased container): macOS over read-only layers, then the same in a box.
#   1. In the container itself, with a new, empty prefix over the prepared one: it boots to a desktop, what macOS had deleted
#      stays deleted, and nothing was written into the two layers below.
#   2. In a box (docs/box.md), made by tools/box/make-box.c in a container that has only the rights an agent has: it boots, a
#      program builds and runs, the desktop and a simulator draw, and the box can't undo what its maker covered.
# It takes the image's own prefix for the prepared layer, or IMAGE_PREFIX, a copy of it. Its marks are finished for that, so a
# job runs this last, or with a copy. The box, with a copy, can run beside a boot of this container's own (which must not end
# meanwhile: `juicebox-ci down` ends every server it sees).
# usage: box-test.sh [prepared|box]     (both by default)
set -uo pipefail
here=$(cd "$(dirname "$(readlink -f "$0")")/../.." && pwd)
ROOT=${ROOT:-/root/macos2/root} IMAGE=${IMAGE_PREFIX:-$HOME/.macos-prefix} T=/root/box-test bad=0
R=Library/Developer/CoreSimulator/Profiles/Runtimes
ok() { echo "ok    $*"; }
wrong() { echo "WRONG $*"; bad=1; }
is() { if [ "$2" = "$3" ]; then ok "$1: $2"; else wrong "$1: $2, not $3"; fi; }     # <what> <found> <wanted>
desktop='for i in $(seq 60); do pgrep -qx Dock && break; sleep 1; done; for i in $(seq 40); do screencapture -x "$1" && [ $(stat -f %z "$1") -gt 2000000 ] && exit 0; sleep 1; done; exit 1'

# (its icons are drawn one by one and put on the screen together: on a busy machine nothing changed for two minutes, with five of them
# still to come (2026-12-30). So it waits for the icons and widgets themselves, not for the screen to be still, and says what is missing
# when the time is over, with a coarse drawing of the widgets, so that the log of a job shows what was there instead.)
phone='xcrun swiftc -O -o home-screen "$2" || exit 2
U=$(xcrun simctl create box "iPhone 17 Pro") && xcrun simctl boot $U && xcrun simctl bootstatus $U > /dev/null || { echo "it does not boot"; exit 1; }
while [ $SECONDS -lt 700 ]; do
	xcrun simctl io $U screenshot "$1" > /dev/null 2>&1; ./home-screen "$1" > found.txt && { cat found.txt; echo "all there after $SECONDS s"; exit 0; }
	now=$(sed -n "s/^WRONG \(.*[:,]\) .*%, at least.*/\1/p" found.txt | tr "\n" " "); [ "$now" = "$last" ] || { last=$now; echo "$SECONDS s, not yet: $now"; }
	sleep 3
done; ./home-screen --draw "$1"; echo "not all there after $SECONDS s; the processes of the widgets:"
ps -axo pid,stat,etime,time,command | sed -n -E "s/ \/Library\/Developer.*\/(chronod|GeneralMapsWidget|CalendarWidgetExtension)( .*)?$/ \1/p"; exit 1'

[ -n "${IMAGE_PREFIX:-}" ] && [ "${1:-}" = box ] || juicebox-ci down > /dev/null 2>&1
mkdir -p "$T"
[ -x "$T/overlay-marks" ] || swiftc -O -static-stdlib "$here/tools/image/overlay-marks.swift" -o "$T/overlay-marks" || exit 2
"$T/overlay-marks" "$IMAGE" "$ROOT" || exit 1

prepared() {
	local gone
	echo "== over the prepared layer, in the container ($(date -u +%T))"
	rm -rf "$T/prefix" "$T/prefix.workdir"; mkdir -p "$T/work"; chmod 777 "$T/work"; touch "$T/began"
	export DPREFIX=$T/prefix PREPARED=$IMAGE ROOT
	# (a file that is Apple's, whose deletion is in the prepared layer)
	gone=$(find "$IMAGE" -xdev -type c -printf '%P\n' 2>/dev/null | while read -r f; do [ -e "$ROOT/$f" ] && { echo "$f"; break; }; done)
	juicebox-ci up || { wrong "it doesn't boot"; return; }
	cd "$T/work" || exit 2
	is "the version" "$(juicebox-ci run --timeout 60 -- sw_vers -productVersion)" "$(python3 -c 'import plistlib, sys; print(plistlib.load(open(sys.argv[1], "rb"))["ProductVersion"])' "$ROOT/System/Library/CoreServices/SystemVersion.plist")"
	juicebox-ci run --timeout 150 -- /bin/bash -c "$desktop" desktop desktop.png && ok "the desktop is drawn" || wrong "no desktop"
	[ -z "$gone" ] || { juicebox-ci run --root --timeout 60 -- /bin/test -e "/$gone"; is "a deleted file is there (/$gone), test's exit status" $? 1; }
	juicebox-ci down
	is "files written below" "$(find "$ROOT" "$IMAGE" -xdev -cnewer "$T/began" 2>/dev/null | head -5 | tr '\n' ' ')" ""
	cd /; unset DPREFIX PREPARED
}

# Who draws the widgets and who shows them, each with its state, and what its threads wait on, equal ones counted: for a widget that
# stays empty (S83), and from a good run to compare it with. Read from Linux, so that nothing more is asked of the simulator.
widgets() {
	local name p t found
	for name in chronod CalendarWidgetExtension GeneralMapsWidget SpringBoard backboardd; do
		found=
		for p in /proc/[0-9]*; do
			[[ $({ tr '\0' '\n' < "$p/cmdline" | head -1; } 2> /dev/null) == */RuntimeRoot/*/$name ]] || continue
			found=1; echo "$name: $(awk '/^(State|Threads):/ { $1 = ""; printf "%s ", $0 }' "$p/status") threads, processor time $(ps -o time= -p "${p#/proc/}"), started $(ps -o etime= -p "${p#/proc/}") ago"
			for t in "$p"/task/*; do echo "   $(cat "$t/wchan" 2> /dev/null), call $(cut -d ' ' -f 1 "$t/syscall" 2> /dev/null)"; done | sort | uniq -c
		done
		[ -n "$found" ] || echo "$name: doesn't run"
	done
}

# the container an agent has: few rights, parts of /proc covered or only to read
like_an_agents() {
	unshare --net --mount --pid --fork --kill-child --propagation private bash -c '
		mount -t proc proc /proc
		for f in keys timer_list; do [ ! -e /proc/$f ] || mount --bind /dev/null /proc/$f; done
		for d in bus fs irq sys; do mount --bind /proc/$d /proc/$d; mount -o remount,bind,ro /proc/$d; done
		ip link set lo up
		exec setpriv --ambient-caps=-all --bounding-set='"$RIGHTS"' --inh-caps=-all sleep 77777'
}
RIGHTS=-all,+chown,+dac_override,+fowner,+fsetid,+kill,+setgid,+setuid,+setpcap,+net_bind_service,+net_raw,+sys_chroot,+audit_write,+setfcap

box() {
	local C P shot
	echo "== in a box ($(date -u +%T))"
	cc -static -O1 -Wno-unused-result -o "$T/make-box" "$here/tools/box/make-box.c" || exit 2
	echo 8192 > /proc/sys/fs/inotify/max_user_instances
	rm -rf "$T/boxes"; mkdir -p "$T/boxes/one"; chown 501:20 "$T/boxes/one"
	like_an_agents &
	for i in $(seq 50); do C=$(ps -eo pid=,args= | awk '$2 == "sleep" && $3 == 77777 { print $1; exit }'); [ -n "$C" ] && break; sleep 0.1; done
	[ -n "$C" ] || { wrong "no container"; return; }
	P=$("$T/make-box" "$C" one "$T/boxes" /usr /etc /opt "$here" "+$ROOT" "+$IMAGE") || { wrong "no box"; kill -9 $C; return; }
	P=$(awk '{ print $4 }' <<< "$P")   # (its number in the container)
	inside() { nsenter -t "$C" -m -p -n setpriv --ambient-caps=-all --bounding-set=$RIGHTS --inh-caps=-all nsenter -t "$P" -U -m -p -n -i -u \
		env -i HOME=/work PATH=/usr/local/bin:/usr/bin:/bin:/usr/sbin:/sbin DPREFIX="$T/boxes/one/prefix" PREPARED="$IMAGE" ROOT="$ROOT" setsid -w sh -c 'cd /work && exec "$@"' in "$@" < /dev/null; }
	mac() { inside "$here/tools/ci/juicebox-ci" run "$@"; }
	inside "$here/tools/ci/juicebox-ci" up 240 || { wrong "it doesn't boot"; inside cat /run/box/second/log /var/tmp/juicebox-ci/boot.log | tail -20; kill -9 $C; return; }
	local user status began=$SECONDS
	user=$(mac --timeout 60 -- /usr/bin/id -un); status=$?
	if [ $status = 124 ]; then wrong "who runs there: no answer within 60 s"
	elif [ $status != 0 ]; then wrong "who runs there: id ended with status $status after $((SECONDS - began)) s"
	else is "who runs there, said after $((SECONDS - began)) s" "$user" tester; fi
	mac --timeout 200 -- /bin/bash -c 'echo "print(6 * 7)" > six.swift && xcrun swiftc six.swift -o six && ./six' | tail -1 | { read -r n; is "a program built there says" "$n" 42; [ $bad = 0 ]; } || bad=1
	is "its file's owner, outside" "$(stat -c %u:%g "$T/boxes/one/work/six")" 0:0
	mac --timeout 150 -- /bin/bash -c "$desktop" desktop desktop.png && ok "the desktop is drawn" || wrong "no desktop"
	mac --timeout 800 -- /bin/bash -c "$phone" phone home.png "/Volumes/SystemRoot$here/tools/appkit/home-screen.swift" &&
		ok "the simulator's Home Screen has its icons and widgets" || wrong "no Home Screen, or icons or widgets are missing: look at boxes/one/work/home.png"
	echo "the widgets' programs:"; widgets
	# what the box's root can't do: each fails, and says why (a command that fails for another reason shows nothing)
	refused() { local what=$1 why=$2 said; shift 2
		if said=$(inside env LC_ALL=C "$@" 2>&1); then wrong "not so: $what"; elif [[ $said == *"$why"* ]]; then ok "$what"; else wrong "$what? It failed otherwise: $said"; fi; }
	refused "the kernel's settings can't be written" "Read-only file system" sh -c 'echo x > /proc/sys/kernel/core_pattern'
	refused "no /proc of its own" "permission denied" sh -c 'mkdir -p /work/p && mount -t proc proc /work/p'
	# (timer_list says every timer of the machine. "Not mounted" are umount's words for EINVAL, the kernel's answer for a locked mount: so
	# first that there is one, and that it is still there afterwards)
	is "covers over /proc/timer_list, of $(wc -l < /proc/timer_list) lines" "$(inside grep -c ' /proc/timer_list ' /proc/self/mountinfo)" 1
	refused "the cover can't be taken away" "not mounted" umount /proc/timer_list
	is "lines of /proc/timer_list in the box" "$(inside sh -c 'umount -l /proc/timer_list 2> /dev/null; wc -l < /proc/timer_list')" 0
	refused "Apple's files can't be written" "Read-only file system" touch "$ROOT/box-was-here"
	kill -9 "$C"; wait   # (the first process of the container: everything in it ends with it, the box too)
}

for part in ${1:-prepared box}; do $part; done
echo "== done ($(date -u +%T))"
exit $bad
