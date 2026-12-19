#!/usr/bin/env python3
"""Which evaluation orders give reassoc.swift's results (a directory of reassoc.in.bin and reassoc.<kernel>.bin).
For each sum: every full binary tree over its signed terms, each addition rounded to half; plus "exact" (one rounding
at the end). Prints the orders that match every item."""
import math, struct, sys
d = sys.argv[1]
N = 16384
raw = open(f'{d}/reassoc.in.bin', 'rb').read()
V = [struct.unpack_from('<9e', raw, i * 18) for i in range(N)]

def h(x):
    try: return struct.unpack('e', struct.pack('e', x))[0]
    except OverflowError: return math.copysign(math.inf, x)
def f32(x): return struct.unpack('f', struct.pack('f', x))[0]
def trees(n):
    ts = [0]
    for k in range(1, n):
        ts = [u for t in ts for u in insert(t, k)]
    return ts
def insert(t, k):
    out = [(t, k)]
    if isinstance(t, tuple):
        out += [(a, t[1]) for a in insert(t[0], k)] + [(t[0], b) for b in insert(t[1], k)]
    return out
def ev(t, v): return v[t] if isinstance(t, int) else h(ev(t[0], v) + ev(t[1], v))
def show(t, names): return names[t] if isinstance(t, int) else '(%s + %s)' % (show(t[0], names), show(t[1], names))

# kernel: (output lane, names, signed terms of the inputs, the source's own tree)
two = lambda x: h(2 * x)
K = {
    'sobel.x': (0, ['R2', 'TR', 'BR', '-L2', '-TL', '-BL'], lambda v: [two(v[4]), v[2], v[3], -two(v[5]), -v[0], -v[1]], '(((0,1),2),(5,(3,4)))'),
    'sobel.y': (1, ['D2', 'BL', 'BR', '-U2', '-TL', '-TR'], lambda v: [two(v[6]), v[1], v[3], -two(v[7]), -v[0], -v[2]], '(((0,1),2),(5,(3,4)))'),
    'sub_of_sums': (0, ['a', 'b', 'c', '-d', '-e', '-f'], lambda v: [v[0], v[1], v[2], -v[3], -v[4], -v[5]], '(((0,1),2),(5,(3,4)))'),
    'left_chain': (0, list('abcde'), lambda v: list(v[:5]), '((((0,1),2),3),4)'),
    'right_chain': (0, list('abcde'), lambda v: list(v[:5]), '(0,(1,(2,(3,4))))'),
    'pairs': (0, list('abcd'), lambda v: list(v[:4]), '((0,1),(2,3))'),
    'a_minus_sum': (0, ['a', '-b', '-c'], lambda v: [v[0], -v[1], -v[2]], '(0,(1,2))'),
    'sum_minus_a': (0, ['a', 'b', '-c'], lambda v: [v[0], v[1], -v[2]], '((0,1),2)'),
    'sum_minus_sum': (0, ['a', 'b', '-c', '-d'], lambda v: [v[0], v[1], -v[2], -v[3]], '((0,1),(2,3))'),
    'three.x': (0, list('abc'), lambda v: list(v[:3]), '((0,1),2)'),
    'three.y': (1, list('abc'), lambda v: list(v[:3]), '(0,(1,2))'),
}
for name, (lane, names, terms, src) in K.items():
    try: res = open(f'{d}/reassoc.{name.split(".")[0]}.bin', 'rb').read()
    except FileNotFoundError: continue
    got = [struct.unpack_from('<2e', res, i * 4)[lane] for i in range(N)]
    T = [list(terms(V[i])) for i in range(N)]
    match = []
    for t in trees(len(names)):
        if all(ev(t, T[i]) == got[i] or (math.isnan(got[i]) and math.isnan(ev(t, T[i]))) for i in range(N)): match.append(show(t, names))
    exact = all(h(math.fsum(T[i])) == got[i] for i in range(N))
    srct = eval(src)
    print('%-14s source %s | matching orders: %s%s' % (name, show(srct, names), ', '.join(match) if match else 'none',
          ' | exact (one rounding) matches' if exact else ''))
