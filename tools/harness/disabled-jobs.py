#!/usr/bin/env python3
# The system jobs a juicebox boot keeps from starting, because in the container they crash again and again (each
# found by darlingserver's "crash loop:" line, which boot-run.sh warns of; docs/tracing.md, "Jobs disabled in
# juicebox"). They are disabled with launchd's own overrides, the files `launchctl disable` writes, so that
# `launchctl print-disabled system` (or gui/501) shows them, and they stop being disabled with --remove, or when a line
# goes from this list. The fault behind each is its own item: once it is fixed, the line goes.
# launchd here still starts some disabled jobs when their service is asked for: those (BOOTOUT) are also booted out at
# boot, by a LaunchDaemon of the prefix's (dev.juicebox.bootout, in <prefix>/Library/LaunchDaemons), the system's at
# once and a gui domain's once it is there; what it did is in /tmp/juicebox-bootout.out of the lease.
#   disabled-jobs.py <prefix> [--remove]       (boot.sh runs it at every boot)
import os, plistlib, sys

# (domain, label, symptom: what it does in the container, measured on local/juicebox:2, 2026-12-09): jobs the override
# keeps off. (geod is an XPC service, which no job of its own starts: docs/tracing.md.)
JOBS = [
    ("system", "com.apple.security.cryptexd",
     "cryptexd: libimage4 panics in _darwin_el0_init (SIGTRAP), again every 10 s"),
    ("gui/501", "com.apple.privatecloudcomputed", "privatecloudcomputed: SIGTRAP soon after it starts, again and again"),
]

# (domain, label, symptom): jobs launchd starts though disabled, booted out at boot as well
BOOTOUT = [
    ("system", "com.apple.mobileactivationd",
     "mobileactivationd: SIGTRAP after \"libMobileGestalt: invalid product id '(null)'\" and \"cannot find io registry "
     "entry for IOPMUPrimary\", again every 10 s"),
    ("system", "com.apple.rtcreportingd", "rtcreportingd: SIGTRAP, again and again"),
    ("gui/501", "com.apple.avconferenced", "avconferenced: SIGSEGV soon after it starts, again and again"),
]
JOBS = JOBS + BOOTOUT

prefix = sys.argv[1]
remove = "--remove" in sys.argv[2:]
d = os.path.join(prefix, "private/var/db/com.apple.xpc.launchd")
os.makedirs(d, exist_ok=True)
for domain in sorted({j[0] for j in JOBS}):
    name = "disabled.plist" if domain == "system" else "disabled.%s.plist" % domain.split("/")[1]
    path = os.path.join(d, name)
    overrides = plistlib.load(open(path, "rb")) if os.path.exists(path) else {}
    wanted = dict(overrides)
    for dom, label, _ in JOBS:
        if dom == domain:
            if remove:
                wanted.pop(label, None)
            else:
                wanted[label] = True
    if wanted != overrides:
        with open(path, "wb") as f:
            plistlib.dump(wanted, f)

# the LaunchDaemon that boots out BOOTOUT's jobs at every boot (gone with --remove)
plist = os.path.join(prefix, "Library/LaunchDaemons/dev.juicebox.bootout.plist")
script = os.path.join(prefix, "private/var/db/juicebox-bootout.sh")
if remove:
    for path in (plist, script):
        if os.path.exists(path):
            os.remove(path)
else:
    lines = ["# (written by tools/harness/disabled-jobs.py) jobs launchd starts though disabled, booted out at boot"]
    for domain, label, _ in BOOTOUT:
        if domain == "system":
            lines.append('/bin/launchctl bootout system/%s; echo "bootout system/%s: $?"' % (label, label))
    for domain in sorted({j[0] for j in BOOTOUT if j[0] != "system"}):
        lines.append("i=0; while [ $i -lt 180 ] && ! /bin/launchctl print %s > /dev/null 2>&1; do sleep 1; i=$((i + 1)); done" % domain)
        for dom, label, _ in BOOTOUT:
            if dom == domain:
                lines.append('/bin/launchctl bootout %s/%s; echo "bootout %s/%s: $? (after ${i} s)"' % (dom, label, dom, label))
    text = "\n".join(lines) + "\n"
    if not os.path.exists(script) or open(script).read() != text:
        with open(script, "w") as f:
            f.write(text)
    job = {"Label": "dev.juicebox.bootout", "ProgramArguments": ["/bin/sh", "/private/var/db/juicebox-bootout.sh"],
           "RunAtLoad": True, "StandardOutPath": "/Volumes/SystemRoot/tmp/juicebox-bootout.out",
           "StandardErrorPath": "/Volumes/SystemRoot/tmp/juicebox-bootout.out"}
    os.makedirs(os.path.dirname(plist), exist_ok=True)
    if not os.path.exists(plist) or plistlib.load(open(plist, "rb")) != job:
        with open(plist, "wb") as f:
            plistlib.dump(job, f)
