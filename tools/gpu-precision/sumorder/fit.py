#!/usr/bin/env python3
"""sumorder fit: for each kernel of a spec file, the evaluation trees over its signed terms that give the measured
results exactly (each addition rounded to half). Spec lines: `kernel lane: term term ...`, a term `[-][2*]v<k>`
(input k of the item, negated, doubled). Prints the matching trees, or the closest ones with their miss counts.
  fit.py <dir> <spec>"""
import math, struct, sys
d, spec = sys.argv[1], sys.argv[2]
N = 16384
raw = open(f'{d}/in.bin', 'rb').read()
V = [struct.unpack_from('<9e', raw, i * 18) for i in range(N)]
def h(x):
    try: return struct.unpack('e', struct.pack('e', x))[0]
    except OverflowError: return math.copysign(math.inf, x)
def trees(n):
    ts = [0]
    for k in range(1, n): ts = [u for t in ts for u in insert(t, k)]
    return ts
def insert(t, k):
    out = [(t, k)]
    if isinstance(t, tuple): out += [(a, t[1]) for a in insert(t[0], k)] + [(t[0], b) for b in insert(t[1], k)]
    return out
def ev(t, v): return v[t] if isinstance(t, int) else h(ev(t[0], v) + ev(t[1], v))
def show(t, n): return n[t] if isinstance(t, int) else '(%s + %s)' % (show(t[0], n), show(t[1], n))
def term(s):
    neg = s.startswith('-'); s = s[1:] if neg else s; two = s.startswith('2*'); s = s[2:] if two else s; k = int(s[1:])
    return lambda v: (-1 if neg else 1) * (h(2 * v[k]) if two else v[k])
for line in open(spec):
    line = line.split('#')[0].strip()
    if not line: continue
    head, body = line.split(':')
    kernel, lane = head.split(); lane = int(lane)
    names = body.split(); fs = [term(s) for s in names]
    got = [struct.unpack_from('<2e', open(f'{d}/{kernel}.bin', 'rb').read(), i * 4)[lane] for i in range(N)]
    T = [[f(V[i]) for f in fs] for i in range(N)]
    scored = []
    for t in trees(len(names)):
        miss = 0
        for i in range(N):
            if ev(t, T[i]) != got[i]:
                miss += 1
                if miss > 200: break
        scored.append((miss, show(t, names)))
    scored.sort()
    exact = [s for m, s in scored if m == 0]
    print('%-14s %d | %s' % (kernel, lane, ('= ' + ' | '.join(exact)) if exact else 'closest: ' + ' | '.join('%s (%d)' % (s, m) for m, s in scored[:3])))
