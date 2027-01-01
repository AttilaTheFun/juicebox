#!/bin/bash
# Boots a container on Apple's root (and, with PREPARED, macOS as its first start left it: tools/harness/layers.sh) with a program of the root as its first process (Apple's launchd by default) for
# some seconds, and shows what that process wrote. APPLEHOST_VERBOSE=1: every system call of every Apple process.
#   boot.sh <Apple root> [program, default /sbin/launchd] [seconds, default 30]
# Passed on to darlingserver: JUICEBOX_CRASH_REPORTS (crash reports: 0 off, else the seconds a crashing process waits
# for its reporter; unset, off; patch-crash.py), DSERVER_LOG_CATEGORIES and DTAPE_LOG_SAFE_STUBS (its logging).
ROOT=${1:?usage: boot.sh <root> [program] [seconds]}
INIT=${2:-/sbin/launchd}
WAIT=${3:-30}
export DPREFIX=${DPREFIX:-$HOME/.macos-prefix}
LOG=$(mktemp /tmp/macos-boot.XXXXXX)
stop() { for p in $(ps -eo pid,args | awk -v d="darlingserver $DPREFIX" 'index($0, d) && !/awk/ {print $1}'); do kill -9 "$p"; done; }
stop; sleep 1
. "$(dirname "${BASH_SOURCE[0]}")/tools/harness/layers.sh"
# (what is changed below, where a prepared layer has it)
prefix_file "Library/Application Support/com.apple.TCC/TCC.db"{,-wal,-shm} \
	"Users/tester/Library/Group Containers/group.com.apple.replayd/ScreenCaptureApprovals.plist" \
	Library/Preferences/SystemConfiguration/com.apple.DiskArbitration.diskarbitrationd.plist Library/Preferences/com.apple.loginwindow.plist \
	System/Library/LaunchDaemons/dev.agent-sim.iokitd.plist private/etc/hosts
if [ -n "$PREPARED" ]; then
	for f in "$PREPARED"/private/var/db/com.apple.xpc.launchd/disabled*.plist; do prefix_file "${f#"$PREPARED/"}"; done
	prefix_folder Users/Shared
	# (the shader caches of the prepared layer's own boots; mtlvk and Mesa add to theirs)
	for f in "$PREPARED"/../cache/*; do
		[ -e "$f" ] && [ ! -e "$HOME/.cache/$(basename "$f")" ] && mkdir -p "$HOME/.cache" && cp -a "$f" "$HOME/.cache/"
	done
fi
# iokitd's trace (every GPU command, into /tmp/iokitd.err) only with IOKITD_TRACE=1, and then this boot's alone. It
# was on in every root, and kept across boots: 5.3 GB on a lease that had booted all day, its disk 95% full. Apple's
# root itself is never written at a boot: other boots may share it, read-only. What differs goes into the prefix.
prefix_folder System/Library/LaunchDaemons
python3 - "$ROOT/System/Library/LaunchDaemons/dev.agent-sim.iokitd.plist" "$DPREFIX/System/Library/LaunchDaemons/dev.agent-sim.iokitd.plist" "${IOKITD_TRACE:-}" <<'PY'
import os, plistlib, sys
root, ours = sys.argv[1:3]
seen = ours if os.path.exists(ours) else root
if os.path.exists(seen):
    with open(seen, "rb") as f:
        plist = plistlib.load(f)
    env = plist.setdefault("EnvironmentVariables", {})
    wanted = sys.argv[3] == "1"
    if wanted != ("IOKITD_TRACE" in env):
        if wanted:
            env["IOKITD_TRACE"] = "1"
        else:
            del env["IOKITD_TRACE"]
        with open(ours, "wb") as f:
            plistlib.dump(plist, f)
PY
: > /tmp/iokitd.err
# the system jobs kept from starting, which crash again and again in the container (tools/harness/disabled-jobs.py)
python3 "$(dirname "${BASH_SOURCE[0]}")/tools/harness/disabled-jobs.py" "$DPREFIX"
# As many processors as the container's share of them (its cgroup's cpu.max): where the share is smaller than the
# processors this may run on (8 of 9 in a Nimbus lease), the boot is held to the first so many of them. What Apple's
# programs are told is then both what they can use and one more than the highest processor's number (install.sh:
# with nine processors' numbers and a count of 8, the simulator's SpringBoard ended soon after the home screen).
if read -r quota period < /sys/fs/cgroup/cpu.max 2>/dev/null && [ "$quota" != max ] && [ "${period:-0}" -gt 0 ] && command -v taskset > /dev/null; then
	share=$(( (quota + period - 1) / period ))
	allowed=$(taskset -pc $$ 2>/dev/null | sed 's/.*: //')
	list=$(python3 -c '
import sys
cpus = []
for part in sys.argv[1].split(","):
    a, _, b = part.partition("-")
    cpus += range(int(a), int(b or a) + 1)
n = int(sys.argv[2])
print(",".join(map(str, cpus[:n])) if 0 < n < len(cpus) else "")' "$allowed" "$share" 2>/dev/null)
	[ -n "$list" ] && taskset -pc "$list" $$ > /dev/null
fi
# The Mac's UUID (gethostuuid, IOPlatformUUID) is made from Linux's machine ID, which a container's image leaves
# empty. Without one gethostuuid fails, and clang, whose lock on a module being built names its owner by that UUID,
# gives the lock up: compiles that run side by side each build the same modules into the shared cache and read each
# other's half-written ones ("module 'os_object' is defined in both X and X"). One is made here, once; the prefix's own,
# which darlingserver reads after the system's, where /etc can't be written.
if [ ! -s /etc/machine-id ] && ! { tr -d - < /proc/sys/kernel/random/uuid > /etc/machine-id; } 2>/dev/null; then
	mkdir -p "$DPREFIX" && { [ -s "$DPREFIX/.darling-machine-id" ] || tr -d - < /proc/sys/kernel/random/uuid > "$DPREFIX/.darling-machine-id"; } \
		|| echo "boot.sh: no /etc/machine-id, and none could be made" >&2
fi
# The network as Linux has it, for configd (dev.agent-sim.network, made by make-root.sh, runs this at boot): the
# default route's interface, its address and mask, the router, resolv.conf's name servers. Said again until configd
# has taken it (it starts beside this).
NET_IF=$(ip -4 route show default 2>/dev/null | awk '{for (i = 1; i < NF; i++) if ($i == "dev") { print $(i + 1); exit }}')
NET_ROUTER=$(ip -4 route show default 2>/dev/null | awk '{for (i = 1; i < NF; i++) if ($i == "via") { print $(i + 1); exit }}')
NET_CIDR=$(ip -4 -o addr show dev "${NET_IF:-none}" 2>/dev/null | awk '{print $4; exit}')
NET_DNS=$(awk '$1 == "nameserver" && $2 !~ /:/ { printf "%s ", $2 }' /etc/resolv.conf 2>/dev/null)
if [ -n "$NET_IF" ] && [ -n "$NET_CIDR" ] && [ -d "$ROOT/private/var/db" ]; then
	NET_ADDR=${NET_CIDR%/*}
	bits=${NET_CIDR#*/}; mask=$(( 0xffffffff << (32 - bits) & 0xffffffff ))
	NET_MASK=$(( mask >> 24 & 255 )).$(( mask >> 16 & 255 )).$(( mask >> 8 & 255 )).$(( mask & 255 ))
	prefix_folder private/var/db
	cat > "$DPREFIX/private/var/db/agent-sim-network.sh" <<NETWORK
for try in 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15 16 17 18 19 20; do
/usr/sbin/scutil <<END
d.init
d.add Active TRUE
set State:/Network/Interface/$NET_IF/Link
d.init
d.add Addresses * $NET_ADDR
d.add SubnetMasks * $NET_MASK
set State:/Network/Interface/$NET_IF/IPv4
d.init
d.add Addresses * $NET_ADDR
d.add SubnetMasks * $NET_MASK
${NET_ROUTER:+d.add Router $NET_ROUTER}
d.add InterfaceName $NET_IF
set State:/Network/Service/AGENT-SIM-0/IPv4
d.init
d.add ServerAddresses * ${NET_DNS:-1.1.1.1}
set State:/Network/Service/AGENT-SIM-0/DNS
END
/usr/sbin/scutil --dns 2>/dev/null | /usr/bin/grep -q "nameserver\\[0\\]" && exit 0
sleep 2
done
NETWORK
fi
# The container's own names (its /etc/hosts: a Nimbus CI runner's nimbus.internal, the Bazel cache's host) for the
# Mac's resolver, which reads its own /etc/hosts and otherwise asks the name servers, which don't know them: a build in
# the Mac then can't reach the cache (and a Visor job once sat 37 minutes with its cache lookups pending after that
# failure). The Mac's own file comes first, and the container's IPv4 names, but localhost's, are added after it on every
# boot, in the prefix's copy. Loopback names too: a Nimbus runner with no network names nimbus.internal 127.0.0.1
# (its egress-forward listens there), and the Mac shares the container's loopback.
if [ -f "$ROOT/private/etc/hosts" ] && [ -r /etc/hosts ]; then
	prefix_folder private/etc
	hosts=$DPREFIX/private/etc/hosts; [ -f "$hosts" ] || hosts=$ROOT/private/etc/hosts
	{ sed "/^# the container's names (juicebox/,\$d" "$hosts"
	  echo "# the container's names (juicebox boot.sh)"
	  awk '$1 ~ /^[0-9]+\.[0-9]+\.[0-9]+\.[0-9]+$/ {
		out = $1; n = 0
		for (i = 2; i <= NF && $i !~ /^#/; i++) if ($i !~ /^localhost/) { out = out " " $i; n++ }
		if (n) print out
	  }' /etc/hosts
	} > "$DPREFIX/private/etc/hosts.new" && chmod 644 "$DPREFIX/private/etc/hosts.new" && mv "$DPREFIX/private/etc/hosts.new" "$DPREFIX/private/etc/hosts" \
		|| echo "boot.sh: the container's names could not be given to the Mac (/etc/hosts)" >&2
fi
# IPv6 that leads nowhere: a Nimbus container has a unique local address (fd..) and a default route its router
# advertises, with nothing behind it, so a connection to a global IPv6 address waits until it times out where a Mac
# without IPv6 fails at once. Programs that try a name's IPv6 address first (bazelisk: "dial tcp [2600:...]: i/o
# timeout" after 30 s) never got to its IPv4 one. With only such addresses, global IPv6 is said to be unreachable.
if ip -6 route show default 2>/dev/null | grep -q . && ! ip -6 -o addr show scope global 2>/dev/null | awk '{print $4}' | grep -qv '^f[cd]'; then
	ip -6 route replace unreachable 2000::/3 metric 1 2>/dev/null || echo "boot.sh: IPv6 leads nowhere and could not be marked unreachable" >&2
fi
# ping without root: Linux lets a group range open ICMP datagram sockets, by default nobody
echo "0 2147483647" > /proc/sys/net/ipv4/ping_group_range 2>/dev/null || true
# Linux lends a user 128 inotify instances; the emulation makes one for each watched file's kqueue (a vnode event
# source of libdispatch). A logged-in desktop gets by; with an iOS simulator's processes beside it the next watch
# fails ("Too many open files"), which libdispatch takes for a bug in its client and stops the process: the
# simulator's backboardd, every ten seconds.
for limit in max_user_instances:65536 max_user_watches:1048576; do
	f=/proc/sys/fs/inotify/${limit%%:*}
	[ "$(cat $f 2>/dev/null || echo 0)" -ge "${limit##*:}" ] || echo "${limit##*:}" > $f 2>/dev/null || echo "boot.sh: could not raise $f" >&2
done
# The folder every user of a Mac shares: anyone may put files in it, only their owner may take them away (as on a Mac;
# the prefix made it 0755, so a program run as the user couldn't write there).
[ ! -d "$DPREFIX/Users/Shared" ] || chmod 1777 "$DPREFIX/Users/Shared"
# Screen recording is allowed for the programs a test or an agent takes screenshots with. macOS asks its privacy
# database (TCC) and never prompts for a platform binary: with no entry, `screencapture` said "could not create image
# from display" and replayd "The user declined TCCs for application, window, display capture". A Mac VM image has
# such entries made for it. The database is tccd's own, made at the first boot: the entries go in from the second.
TCC_DB="$DPREFIX/Library/Application Support/com.apple.TCC/TCC.db"
if [ -f "$TCC_DB" ]; then
	python3 - "$TCC_DB" <<'PY' || echo "boot.sh: screen recording was not granted" >&2
import sqlite3, sys
db = sqlite3.connect(sys.argv[1])
# (a client is a path, type 1, or a bundle identifier, type 0; 2 is allowed, reason 4 "system set")
for client, kind in (("/usr/sbin/screencapture", 1), ("com.apple.screencapture", 0), ("/usr/libexec/sshd-keygen-wrapper", 1), ("com.apple.Terminal", 0),
		("com.apple.dt.Xcode", 0), ("com.apple.dt.Xcode-Helper", 0), ("com.apple.dt.xctest.tool", 0)):
	db.execute("insert or ignore into access (service, client, client_type, auth_value, auth_reason, auth_version, indirect_object_identifier_type, "
		"indirect_object_identifier, flags) values ('kTCCServiceScreenCapture', ?, ?, 2, 4, 1, 0, 'UNUSED', 0)", (client, kind))
# The shells and the SSH helper, as a Nimbus Mac VM image has them (measured on xcode_27_2, 2026-12-16): screen
# recording, accessibility, input monitoring and posting events. A job's steps run in a shell, and macOS holds the
# shell responsible for what its children do.
for service in ("kTCCServiceScreenCapture", "kTCCServiceAccessibility", "kTCCServiceListenEvent", "kTCCServicePostEvent"):
	for client in ("/bin/bash", "/bin/sh", "/bin/zsh", "/usr/libexec/sshd-keygen-wrapper"):
		db.execute("insert or ignore into access (service, client, client_type, auth_value, auth_reason, auth_version, indirect_object_identifier_type, "
			"indirect_object_identifier, flags) values (?, ?, 1, 2, 4, 1, 0, 'UNUSED', 0)", (service, client))
db.commit()
PY
fi
# Screen capture's own approvals (replayd's, beside TCC): without one for the capturing program, the first capture of
# a boot raised "'bash' is requesting to bypass the system private window picker and directly access your screen and
# audio", whose alert took the key window from the app under test, so every Mac proof shot after it showed an
# inactive window (grey title-bar buttons, a dimmed sidebar: isomer's Mac Storybook 88% within 2 levels of a Mac VM's,
# 100% with the approval). A Mac VM image has the approval from when it was made. Refreshed at every boot, so the
# monthly reminder never comes due.
APPROVALS="$DPREFIX/Users/tester/Library/Group Containers/group.com.apple.replayd/ScreenCaptureApprovals.plist"
if [ -d "$DPREFIX/Users/tester/Library" ]; then
	mkdir -p "$(dirname "$APPROVALS")"
	python3 - "$APPROVALS" <<'PY' || echo "boot.sh: screen capture's approvals were not written" >&2
import datetime, os, plistlib, sys
path = sys.argv[1]
approvals = plistlib.load(open(path, "rb")) if os.path.exists(path) else {}
now = datetime.datetime.now(datetime.timezone.utc).replace(tzinfo=None)
for client in ("/usr/sbin/screencapture", "/bin/bash", "/bin/sh", "/bin/zsh", "/usr/libexec/sshd-keygen-wrapper"):
	entry = approvals.get(client, {})
	entry.update({"kScreenCaptureApprovalLastAlerted": now, "kScreenCaptureApprovalLastUsed": now,
		"kScreenCapturePrivacyHintDate": now + datetime.timedelta(days=30), "kScreenCapturePrivacyHintPolicy": 2592000})
	entry.setdefault("kScreenCaptureAlertableUsageCount", 1)
	approvals[client] = entry
plistlib.dump(approvals, open(path, "wb"), fmt=plistlib.FMT_BINARY)
os.chown(os.path.dirname(path), 501, 20)
os.chown(path, 501, 20)
os.chmod(path, 0o600)
PY
fi
# The selected Xcode, as `xcode-select -s` leaves it on a Mac: /private/var/select/developer_dir. A test built with
# Swift Testing finds Testing.framework through it (an rpath of its binary), whatever DEVELOPER_DIR says: Visor's
# proof test ended at launch with "Library not loaded: @rpath/Testing.framework" until the link was there.
if [ -d "$ROOT/Applications/Xcode.app/Contents/Developer" ] && [ -d "$DPREFIX/private/var" ] && [ ! -e "$DPREFIX/private/var/select/developer_dir" ]; then
	mkdir -p "$DPREFIX/private/var/select"
	[ -e "$DPREFIX/private/var/select/sh" ] || ln -s /bin/bash "$DPREFIX/private/var/select/sh"
	ln -sfn /Applications/Xcode.app/Contents/Developer "$DPREFIX/private/var/select/developer_dir"
fi
# What the last boot left to be deleted. launchd moves /private/tmp and the like into /private/var/dirs_cleaner at
# each boot for its dirs_cleaner to delete; nothing deletes it here, so each boot left its predecessor's temporary
# files behind: 447 directories and 21 GB after a week of boots in one prefix, on a 120 GB disk.
if [ -d "$DPREFIX/private/var/dirs_cleaner" ]; then
	find "$DPREFIX/private/var/dirs_cleaner" -mindepth 1 -maxdepth 1 -exec rm -rf {} + 2>/dev/null
fi
# No "The disk you attached was not readable by this computer" alert at login. diskarbitrationd cannot probe the IOMedia
# iokitd publishes (they have no /dev nodes, most likely why), so each volume stays "not mountable" (tools/disks/
# list.m shows what it concluded) and it puts that alert up for the whole disk, in the middle of every screenshot.
# Its own preference turns the alert off; listing the volumes in the mount table (applehost.c) did not. (As with the
# entries above, from the second boot: the first one makes the prefix.)
[ -d "$DPREFIX/Library" ] && python3 - "$DPREFIX/Library/Preferences/SystemConfiguration/com.apple.DiskArbitration.diskarbitrationd.plist" <<'PY'
import os, plistlib, sys
path = sys.argv[1]
try:
	with open(path, "rb") as f: settings = plistlib.load(f)
except OSError: settings = {}
if not settings.get("DADisableUnreadableNotification"):
	settings["DADisableUnreadableNotification"] = True
	os.makedirs(os.path.dirname(path), exist_ok=True)
	with open(path, "wb") as f: plistlib.dump(settings, f)
PY
# The session does not start locked. macOS notes when an automatic login's screen locks, and locks it again at the next
# login, so a prefix (an image, too) whose screen locked once starts locked for ever: windows are drawn, but
# `screencapture -R` makes no picture once the lock's shield is up, some 10 s in (ci:18 was saved so, 2026-12-24).
[ -f "$DPREFIX/Library/Preferences/com.apple.loginwindow.plist" ] && python3 - "$DPREFIX/Library/Preferences/com.apple.loginwindow.plist" <<'PY'
import plistlib, sys
with open(sys.argv[1], "rb") as f: settings = plistlib.load(f)
if settings.pop("autoLoginUserScreenLocked", None):
	with open(sys.argv[1], "wb") as f: plistlib.dump(settings, f, fmt=plistlib.FMT_BINARY)
PY
# The keychain that goes by a program's signature (secd's) starts empty: iokitd has its keys in its memory alone, so what was
# kept in it can't be read any more. Only its own databases go, the user's and the system's; System.keychain, the login
# keychain and the trust settings are other files, and stay.
signature_keychains | while read -r f; do prefix_remove "$f"; done
# ... and the login keychain isn't tied to it, a switch of macOS' own: with keys that last until macOS stops, the next login
# couldn't open the login keychain, would put it aside and make an empty one.
prefix_file Library/Preferences/FeatureFlags/Domain/Security.plist && prefix_folder Library/Preferences/FeatureFlags/Domain && python3 - "$DPREFIX/Library/Preferences/FeatureFlags/Domain/Security.plist" <<'PY'
import plistlib, sys
try:
	with open(sys.argv[1], "rb") as f: switches = plistlib.load(f)
except OSError: switches = {}
if switches.get("ProtectLoginKeychainWithDP") != {"Enabled": False}:
	switches["ProtectLoginKeychainWithDP"] = {"Enabled": False}
	with open(sys.argv[1], "wb") as f: plistlib.dump(switches, f)
PY
# No XProtect scan at every start. XProtect's "startup" jobs (a daemon's and each user's agent's, RunAtLoad) scan for
# known malware when a Mac boots: its remediators one after another, each a full core for a while, some six minutes
# in all. A Mac that stays up pays that once; a container is booted for every job, and the job's first minutes ran
# on one core less (XProtectRemediatorMRTv3 with two minutes of CPU beside a five-minute build; Adload at 91% beside
# a benchmark). The jobs are disabled the way `launchctl disable` records it, in launchd's own lists; the periodic
# scans, which are scheduled activities and do not come up in a boot of minutes, go with them. JUICEBOX_XPROTECT=1
# leaves the lists alone. (From the second boot, like the entries above: the first one makes the prefix.)
if [ -z "$JUICEBOX_XPROTECT" ] && [ -d "$DPREFIX/private/var/db/com.apple.xpc.launchd" ]; then
	python3 - "$DPREFIX/private/var/db/com.apple.xpc.launchd" <<'PY' || echo "boot.sh: XProtect's scans at start were not disabled" >&2
import glob, os, plistlib, sys
directory = sys.argv[1]
lists = {os.path.join(directory, "disabled.plist"): ("com.apple.XProtect.daemon.scan", "com.apple.XProtect.daemon.scan.startup")}
for path in glob.glob(os.path.join(directory, "disabled.[0-9]*.plist")):
	lists[path] = ("com.apple.XProtect.agent.scan", "com.apple.XProtect.agent.scan.startup")
for path, labels in lists.items():
	try:
		with open(path, "rb") as f: disabled = plistlib.load(f)
	except (OSError, plistlib.InvalidFileException): disabled = {}
	if all(disabled.get(label) is True for label in labels):
		continue
	for label in labels: disabled[label] = True
	with open(path, "wb") as f: plistlib.dump(disabled, f)
PY
fi
# The GPU's host for this boot: mtlvk (x86Sim's, in mtlvk/: Metal on Vulkan through metal2vulkan; Mesa's lavapipe
# without a GPU), where iokitd sends what Metal draws (iokitd/MetalHost.h). build-darling.sh builds it; without it
# nothing is drawn.
MTLVK_BIN=${MTLVK:-$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)/mtlvk/target/release/mtlvk}
# (an image set up before mtlvk was here: its x86sim checkout's)
[ -x "$MTLVK_BIN" ] || MTLVK_BIN=$HOME/x86sim-juicebox/linux/mtlvk/target/release/mtlvk
[ -x "$MTLVK_BIN" ] || MTLVK_BIN=$HOME/x86sim/linux/mtlvk/target/release/mtlvk
MTLVK_SOCKET=/tmp/macos-mtlvk.sock
# (METAL_HOST_READY=1: something else already listens there, metalhost/relay.py for a Mac's own Metal: left alone)
[ -f /tmp/macos-mtlvk.pid ] && kill "$(cat /tmp/macos-mtlvk.pid)" 2>/dev/null
[ -n "$METAL_HOST_READY" ] || rm -f "$MTLVK_SOCKET"
if [ -z "$METAL_HOST_READY" ] && [ -x "$MTLVK_BIN" ]; then
	# (MTLVK_VRAM_TARGETS=0 turns mtlvk's "VRAM render targets" off: every render target over an IOSurface is then
	# drawn in the surface's own pages. Slower, and some 3 GB more memory with a simulator up; for telling whether a
	# missing picture is theirs. patches/mtlvk-vram-target-read.patch was one.)
	# (it waits for as long as the boot lasts: by itself it ends after 30 s without a connection, and on a busy machine
	# macOS may take longer than that to ask for it. `stop` and the next boot end it.)
	export MTLVK_IDLE_EXIT=0
	# (juicebox's lavapipe where the image has it, mesa/README.md, and none of the host's Vulkan layers)
	MTLVK_ICD=$(ls /opt/juicebox-mesa/share/vulkan/icd.d/lvp_icd.*.json 2>/dev/null | head -1)
	if [ -n "$MTLVK_ICD" ]; then
		(VK_DRIVER_FILES="$MTLVK_ICD" VK_ICD_FILENAMES="$MTLVK_ICD" VK_LOADER_LAYERS_DISABLE='~all~' setsid "$MTLVK_BIN" "$MTLVK_SOCKET" > /tmp/macos-mtlvk.log 2>&1 < /dev/null & echo $! > /tmp/macos-mtlvk.pid)
	else
		(setsid "$MTLVK_BIN" "$MTLVK_SOCKET" > /tmp/macos-mtlvk.log 2>&1 < /dev/null & echo $! > /tmp/macos-mtlvk.pid)
	fi
	# (until it listens: iokitd asks for it once, and a boot that went on without it drew nothing to its end)
	for i in $(seq 1 600); do [ -S "$MTLVK_SOCKET" ] || ! kill -0 "$(cat /tmp/macos-mtlvk.pid)" 2>/dev/null || { sleep 0.1; continue; }; break; done
	if [ ! -S "$MTLVK_SOCKET" ]; then
		echo "boot.sh: the GPU's host, mtlvk, $(kill "$(cat /tmp/macos-mtlvk.pid)" 2>/dev/null && echo "isn't ready after 60 s" || echo "ended at its start"), and without it nothing is drawn: $(tail -3 /tmp/macos-mtlvk.log)" >&2
		exit 1
	fi
elif [ -z "$METAL_HOST_READY" ]; then
	echo "boot.sh: no mtlvk at ${MTLVK:-$(dirname "${BASH_SOURCE[0]}")/mtlvk/target/release/mtlvk} (build-darling.sh builds it): nothing that the GPU draws will be there" >&2
fi
# The volumes of attached disk images: mount("hfs") in Darling's emulation asks here (disk-images/main.swift)
DISK_IMAGES=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)/disk-images/disk-images
[ -f /tmp/macos-disks.pid ] && kill "$(cat /tmp/macos-disks.pid)" 2>/dev/null
rm -f /tmp/macos-disks.sock
[ ! -x "$DISK_IMAGES" ] || (env -i setsid "$DISK_IMAGES" /tmp/macos-disks.sock > /tmp/macos-disks.log 2>&1 < /dev/null & echo $! > /tmp/macos-disks.pid)
# (a small environment: process 1 inherits it)
env -i PATH=/usr/local/bin:/usr/bin:/bin HOME="$HOME" DPREFIX="$DPREFIX" ${APPLEHOST_VERBOSE:+APPLEHOST_VERBOSE=1} ${JUICEBOX_CRASH_REPORTS:+JUICEBOX_CRASH_REPORTS="$JUICEBOX_CRASH_REPORTS"} ${DSERVER_LOG_CATEGORIES:+DSERVER_LOG_CATEGORIES="$DSERVER_LOG_CATEGORIES"} ${DTAPE_LOG_SAFE_STUBS:+DTAPE_LOG_SAFE_STUBS=1} DARLING_LOWER_PATH="${PREPARED:+$PREPARED:}$ROOT" DSERVER_INIT_LOG="$LOG" DSERVER_INIT="$INIT" setsid timeout "$WAIT" darling shell true < /dev/null &   # (it says why, if darlingserver can't start)
sleep "$WAIT"; sleep 1
stop
[ -f /tmp/macos-disks.pid ] && kill "$(cat /tmp/macos-disks.pid)" 2>/dev/null
[ -f /tmp/macos-mtlvk.pid ] && kill "$(cat /tmp/macos-mtlvk.pid)" 2>/dev/null
if [ -n "$APPLEHOST_VERBOSE" ]; then
	echo "the trace is $LOG ($(wc -l < "$LOG") lines); what the processes wrote:"
	grep -o 'write([0-9]*, "[^"]*' "$LOG" | cut -c1-240 | tail -${LINES_SHOWN:-40}
else
	tail -${LINES_SHOWN:-40} "$LOG"; rm -f "$LOG"
fi
