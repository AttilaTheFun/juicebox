#!/usr/bin/env python3
# The system jobs a juicebox boot keeps from starting, because in the container they crash again and again (each
# found by darlingserver's "crash loop:" line, which boot-run.sh warns of; docs/tracing.md, "Jobs disabled in
# juicebox"). They are disabled with launchd's own overrides, the files `launchctl disable` writes, so that
# `launchctl print-disabled system` (or gui/501) shows them, and they stop being disabled with --remove, or when a line
# moves to FIXED. The fault behind each is its own item: once it is fixed, its line moves to FIXED, whose overrides are
# taken out at every boot (a lease's prefix keeps the ones an earlier boot wrote).
# launchd here still starts some disabled jobs when their service is asked for: those (BOOTOUT) are also booted out at
# boot, by a LaunchDaemon of the prefix's (dev.juicebox.bootout, in <prefix>/Library/LaunchDaemons), the system's at
# once and a gui domain's once it is there; what it did is in /tmp/juicebox-bootout.out of the lease.
#   disabled-jobs.py <prefix> [--remove]       (boot.sh runs it at every boot)
import json, os, plistlib, sys

# The lists are in disabled-jobs.json beside this (runtime/'s `applejuice disabled-jobs` reads the same file): jobs the
# override keeps off, jobs also booted out at boot, and jobs whose fault is fixed, each [domain, label, why].
with open(os.path.join(os.path.dirname(os.path.abspath(__file__)), "disabled-jobs.json")) as f:
    _lists = json.load(f)
BOOTOUT = [tuple(j) for j in _lists["bootout"]]
JOBS = [tuple(j) for j in _lists["jobs"]] + BOOTOUT
FIXED = [tuple(j) for j in _lists["fixed"]]

prefix = sys.argv[1]
remove = "--remove" in sys.argv[2:]
d = os.path.join(prefix, "private/var/db/com.apple.xpc.launchd")
os.makedirs(d, exist_ok=True)
for domain in sorted({j[0] for j in JOBS + FIXED}):
    name = "disabled.plist" if domain == "system" else "disabled.%s.plist" % domain.split("/")[1]
    path = os.path.join(d, name)
    overrides = plistlib.load(open(path, "rb")) if os.path.exists(path) else {}
    wanted = dict(overrides)
    for dom, label, _ in FIXED:
        if dom == domain:
            wanted.pop(label, None)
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
    lines = ["# (written by tools/harness/disabled-jobs.py) jobs launchd starts though disabled, booted out at boot: each tried",
             "# every 5 s for 3 minutes until it is gone (a job is only there once something has asked for it, and a gui",
             "# domain once its session is up), all at once"]
    for domain, label, _ in BOOTOUT:
        target = "%s/%s" % (domain, label)
        lines.append('( i=0; until /bin/launchctl bootout %s 2> /dev/null; do i=$((i + 5)); [ $i -ge 180 ] && break; sleep 5; done; '
                     'echo "bootout %s: $( [ $i -ge 180 ] && echo not done || echo done after ${i} s)" ) &' % (target, target))
    lines.append("wait")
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
