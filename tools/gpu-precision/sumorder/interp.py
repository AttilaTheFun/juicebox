#!/usr/bin/env python3
"""sumorder interp: runs a sumorder kernel's AIR (textual, from air-opt -S) on the CPU over in.bin, each half operation
rounded to half in the order the IR has it, and counts the items whose result differs from a measured <kernel>.bin:
what that IR's order predicts, against what a GPU did. Covers what the probe kernels compile to: loads and stores
through the kernel's buffers, half and integer arithmetic, compares, selects, casts, vector inserts, branches and phis.
  interp.py <measured dir> <file.ll> [kernel ...]"""
import math, re, struct, sys

d, path = sys.argv[1], sys.argv[2]
want = set(sys.argv[3:])
import os; N = int(os.environ.get("INTERP_N", "16384"))  # (INTERP_N: fewer items, for a quick search)
IN = struct.unpack_from('<%de' % (N * 9), open(f'{d}/in.bin', 'rb').read())

def h(x):
    try: return struct.unpack('e', struct.pack('e', x))[0]
    except OverflowError: return math.copysign(math.inf, x)

FLAGS = r'(?: (?:fast|nnan|ninf|nsz|arcp|contract|afn|reassoc|nuw|nsw|exact|inbounds|disjoint|samesign|nneg))*'

def parse(body):
    blocks, order, cur = {}, [], 'entry'
    for raw in body.split('\n'):
        line = raw.split(';')[0].rstrip()
        if not line.strip(): continue
        m = re.match(r'^([\w.]+):', line)
        if m:
            cur = m.group(1); order.append(cur); blocks[cur] = []; continue
        if cur not in blocks: blocks[cur] = []; order.append(cur)
        blocks[cur].append(line.strip())
    return blocks, order

def const(tok):
    if tok in ('true', 'false'): return tok == 'true'
    if tok.startswith('0xH'): return struct.unpack('<e', struct.pack('<H', int(tok[3:], 16)))[0]
    if tok in ('poison', 'undef', 'zeroinitializer'): return 0
    if tok.startswith('<'):  # <2 x half> <half a, half b>
        return [const(x.split()[-1]) for x in tok.strip('<>').split(',')]
    try: return int(tok)
    except ValueError: return float(tok)

def run(blocks, order, params, item):
    env = dict(params)
    def val(tok):
        tok = tok.strip()
        return env[tok] if tok.startswith('%') else const(tok)
    out = None
    bb, prev = order[0], None
    for _ in range(10000):
        nxt = None
        for ins in blocks[bb]:
            if ins.startswith('ret'): return out
            if ins.startswith('br '):
                m = re.match(r'br i1 ([^,]+), label %([\w.]+), label %([\w.]+)', ins)
                nxt = (m.group(2) if val(m.group(1)) else m.group(3)) if m else re.match(r'br label %([\w.]+)', ins).group(1)
                break
            if ins.startswith('store'):
                m = re.match(r'store (<2 x half>|half) (.+?), [^%]*(%[\w.]+)', ins)
                v, p = val(m.group(2)), val(m.group(3))
                if p[0] == 'o': out = v if isinstance(v, list) else [v, 0.0]
                continue
            m = re.match(r'(%[\w.]+) = (\w+)(.*)$', ins)
            if not m: continue
            name, op, rest = m.groups()
            rest = re.sub('^' + FLAGS, '', rest).strip()
            if op in ('fadd', 'fsub', 'fmul', 'fdiv'):
                a, b = [val(x) for x in re.sub(r'^half ', '', rest).split(',')]
                env[name] = h(a + b if op == 'fadd' else a - b if op == 'fsub' else a * b if op == 'fmul' else
                              (a / b if b else math.copysign(math.inf, a) if a else math.nan))
            elif op == 'fneg':
                env[name] = -val(rest.split()[-1])
            elif op == 'select':
                c, a, b = re.match(r'i1 ([^,]+), \w+ ([^,]+), \w+ (.+)$', rest).groups()
                env[name] = val(a) if val(c) else val(b)
            elif op == 'phi':
                for a, lab in re.findall(r'\[ ([^,]+), %([\w.]+) \]', rest):
                    if lab == prev: env[name] = val(a)
            elif op == 'load':
                p = val(re.match(r'[^,]+, [^%]*(%[\w.]+)', rest).group(1))
                env[name] = 15 if p[0] == 'flags' else IN[p[1]]
            elif op == 'getelementptr':
                m2 = re.match(r'(<2 x half>|\w+), [^%]*(%[\w.]+)(.*)$', rest)
                ty, base, idx = m2.group(1), val(m2.group(2)), m2.group(3)
                off = sum(val(x.split()[-1]) for x in idx.split(',') if x.strip())
                env[name] = (base[0], base[1] + off * (2 if ty == '<2 x half>' else 1))
            elif op in ('add', 'sub', 'mul', 'and', 'or', 'xor', 'shl', 'lshr'):
                a, b = [val(x) for x in re.sub(r'^i\d+ ', '', rest).split(',')]
                if isinstance(a, bool): a = int(a)
                if isinstance(b, bool): b = int(b)
                env[name] = {'add': a + b, 'sub': a - b, 'mul': a * b, 'and': a & b, 'or': a | b, 'xor': a ^ b, 'shl': a << b, 'lshr': a >> b}[op]
                if re.match(r'^i1 ', rest): env[name] = bool(env[name] & 1)
            elif op == 'icmp':
                cc, a, b = re.match(r'(\w+) \w+ ([^,]+), (.+)$', rest).groups()
                a, b = int(val(a)), int(val(b))
                env[name] = {'ne': a != b, 'eq': a == b, 'ugt': a > b, 'ult': a < b, 'sgt': a > b, 'slt': a < b, 'uge': a >= b, 'ule': a <= b}[cc]
            elif op in ('zext', 'sext', 'trunc'):
                v = val(re.match(r'\w+ ([^ ]+) to', rest).group(1))
                env[name] = int(v) if isinstance(v, bool) else v
                if rest.endswith('to i1'): env[name] = bool(env[name] & 1)
            elif op == 'insertelement':
                m2 = re.match(r'<2 x half> ([^,]+|<[^>]*>), half ([^,]+), i\d+ (\d+)', rest)
                base = val(m2.group(1)); base = list(base) if isinstance(base, list) else [0.0, 0.0]
                base[int(m2.group(3))] = val(m2.group(2)); env[name] = base
            elif op == 'call':
                raise ValueError('call: ' + ins[:80])
            else:
                raise ValueError('op %s: %s' % (op, ins[:80]))
        if nxt is None: return out
        prev, bb = bb, nxt
    raise ValueError('no return')

src = open(path).read()
def defines(src):
    for m in re.finditer(r'^define [^@]*@(\w+)\(', src, re.M):
        i, depth = m.end(), 1
        while depth:
            depth += {'(': 1, ')': -1}.get(src[i], 0); i += 1
        params = src[m.end():i - 1]
        body = src[src.index('{\n', i) + 2:src.index('\n}', i)]
        yield m.group(1), params, body
for f, params, body in defines(src):
    if want and f not in want: continue
    try: got = open(f'{d}/{f}.bin', 'rb').read()
    except FileNotFoundError: continue
    names = [re.findall(r'%[\w.]+', p)[-1] for p in params.split(',')]
    blocks, order = parse(body)
    bad, err = 0, None
    for i in range(N):
        try:
            r = run(blocks, order, {names[0]: ('v', 9 * i - 9 * i), names[1]: ('o', 0), names[2]: ('flags', 0), names[3]: i}, i)
        except Exception as e:
            err = e; break
        g = struct.unpack_from('<2e', got, i * 4)
        if [x for x in r] != list(g): bad += 1
    print('%-14s %s' % (f, ('cannot interpret: %s' % err) if err else '%d of %d items differ' % (bad, N)))
