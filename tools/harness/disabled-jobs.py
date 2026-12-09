#!/usr/bin/env python3
# The system jobs a juicebox boot keeps from starting, because in the container they crash again and again (each
# found by darlingserver's "crash loop:" line, which boot-run.sh warns of; docs/tracing.md, "Jobs disabled in
# juicebox"). They are disabled with launchd's own overrides, the files `launchctl disable` writes, so that
# `launchctl print-disabled system` (or gui/501) shows them, and they stop being disabled with --remove, or when a line
# goes from this list. The fault behind each is its own item: once it is fixed, the line goes.
#   disabled-jobs.py <prefix> [--remove]       (boot.sh runs it at every boot)
import os, plistlib, sys

# (domain, label, symptom: what it does in the container, measured on local/juicebox:2, 2026-12-09)
JOBS = [
    ("system", "com.apple.security.cryptexd",
     "cryptexd: libimage4 panics in _darwin_el0_init (SIGTRAP), again every 10 s"),
    ("system", "com.apple.mobileactivationd",
     "mobileactivationd: SIGTRAP after \"libMobileGestalt: invalid product id '(null)'\" and \"cannot find io registry "
     "entry for IOPMUPrimary\", again every 10 s"),
    ("gui/501", "com.apple.geodMachServiceBridge",
     "geod: SIGTRAP in a dispatch_once of GeoServices after \"Could not add listener for GEOUseProductionURLs: "
     "GEOConfig.Server.Error\", again every few seconds"),
    ("gui/501", "com.apple.avconferenced", "avconferenced: SIGSEGV soon after it starts, again and again"),
    ("gui/501", "com.apple.privatecloudcomputed", "privatecloudcomputed: SIGTRAP soon after it starts, again and again"),
]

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
