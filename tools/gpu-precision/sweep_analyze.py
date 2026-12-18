#!/usr/bin/env python3
"""sweep.swift's outputs from a Mac and from juicebox, compared: each against the correctly rounded value, each other,
and (for functions of the mantissa) across binades.

    python3 sweep_analyze.py <mac directory> <juicebox directory>
"""
import os
import sys

import numpy as np

mac_dir, lin_dir = sys.argv[1], sys.argv[2]
N_SPAN = 1 << 22


def inputs(r):
    if r.startswith("n"):
        e = int(r[1:])
        return (np.uint32(0x80000000) | (np.uint32(e + 127) << np.uint32(23)) | np.arange(1 << 23, dtype=np.uint32)).view(np.float32)
    if r.startswith("b"):
        e = int(r[1:])
        return ((np.uint32(e + 127) << np.uint32(23)) | np.arange(1 << 23, dtype=np.uint32)).view(np.float32)
    lo, hi = (np.float32(v) for v in r[1:].split("_"))
    i = np.arange(N_SPAN, dtype=np.float32)
    return lo + (hi - lo) * i / np.float32(N_SPAN)


exact = {
    "rcp": lambda x: 1 / x, "div3": lambda x: 3 / x, "rsqrt": lambda x: 1 / np.sqrt(x), "sqrt": np.sqrt,
    "log2": np.log2, "exp2": np.exp2, "log": np.log, "exp": np.exp, "sin": np.sin, "cos": np.cos,
    "powhalf": lambda x: x ** np.float64(np.float32(0.4545)),
}


def ulps(a, b):
    ia = a.view(np.int32).astype(np.int64)
    ib = b.view(np.int32).astype(np.int64)
    return np.abs(ia - ib)


for f in sorted(os.listdir(mac_dir)):
    if not f.endswith(".bin"):
        continue
    name, r = f[:-4].split(".", 1)
    x = inputs(r)
    mac = np.fromfile(os.path.join(mac_dir, f), dtype=np.float32)
    lin = np.fromfile(os.path.join(lin_dir, f), dtype=np.float32) if os.path.exists(os.path.join(lin_dir, f)) else None
    ref = exact[name](x.astype(np.float64)).astype(np.float32)
    um = ulps(mac, ref)
    line = "%-8s %-8s mac vs exact: exact %5.1f%%, max %d ulp" % (name, r, 100 * (um == 0).mean(), um.max())
    if lin is not None:
        ul = ulps(lin, ref)
        line += " | lavapipe vs exact: exact %5.1f%%, max %d | mac == lavapipe %5.1f%%" % (
            100 * (ul == 0).mean(), ul.max(), 100 * (mac.view(np.uint32) == lin.view(np.uint32)).mean())
    print(line)

# functions of the mantissa alone: is binade k's output binade 0's, scaled (same mantissa bits)?
for name, pairs in [("rcp", [("b0", "b1"), ("b0", "b-3"), ("b0", "b20")]), ("rsqrt", [("b0", "b2"), ("b1", "b-7")]),
                    ("sqrt", [("b0", "b2")]), ("div3", [("b0", "b1")])]:
    for a, b in pairs:
        pa, pb = (os.path.join(mac_dir, "%s.%s.bin" % (name, r)) for r in (a, b))
        if not (os.path.exists(pa) and os.path.exists(pb)):
            continue
        ma = np.fromfile(pa, dtype=np.uint32) & np.uint32(0x7FFFFF)
        mb = np.fromfile(pb, dtype=np.uint32) & np.uint32(0x7FFFFF)
        print("%-8s mantissa of %s == mantissa of %s: %5.1f%%" % (name, a, b, 100 * (ma == mb).mean()))
