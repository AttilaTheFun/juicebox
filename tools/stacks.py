# Every thread's stack of a Linux process that runs Darling's or Apple's code, with names: registers from gdb, frames
# by the frame pointer chain out of /proc/<pid>/mem, names from the Mach-O images found in the process's memory
# (their symbol tables are mapped with them) and from llvm-nm for ELF files.
#   stacks.py <linux pid> [frames]
import sys, re, struct, subprocess, bisect, glob, os
pid = int(sys.argv[1]); depth = int(sys.argv[2]) if len(sys.argv) > 2 else 24
mem = open(f"/proc/{pid}/mem", "rb", 0)
def rd(a, n):
    try:
        mem.seek(a); return mem.read(n)
    except Exception: return b""
maps = []
for l in open(f"/proc/{pid}/maps"):
    p = l.split(); a, b = [int(x, 16) for x in p[0].split("-")]
    maps.append((a, b, p[1], int(p[2], 16), p[5] if len(p) > 5 else ""))
images = []  # (text start, text end, name, [(addr, symbol)])
def macho(base):
    h = rd(base, 32)
    if len(h) < 32 or struct.unpack("<I", h[:4])[0] != 0xfeedfacf: return
    ncmds, sizeofcmds = struct.unpack("<II", h[16:24])
    cmds = rd(base + 32, sizeofcmds); o = 0; segs = []; name = None; symtab = None
    for _ in range(ncmds):
        if o + 8 > len(cmds): break
        cmd, size = struct.unpack("<II", cmds[o:o + 8])
        if cmd == 0x19:
            segname = cmds[o + 8:o + 24].rstrip(b"\0").decode(); vmaddr, vmsize, fileoff, filesize = struct.unpack("<QQQQ", cmds[o + 24:o + 56])
            segs.append((segname, vmaddr, vmsize, fileoff))
        elif cmd == 0xd: name = cmds[o + struct.unpack("<I", cmds[o + 8:o + 12])[0]:o + size].split(b"\0")[0].decode()
        elif cmd == 0x2: symtab = struct.unpack("<IIII", cmds[o + 8:o + 24])
        o += size
    text = [s for s in segs if s[0] == "__TEXT"]
    if not text: return
    slide = base - text[0][1]; syms = []
    link = [s for s in segs if s[0] == "__LINKEDIT"]
    if symtab and link:
        symoff, nsyms, stroff, strsize = symtab; lv = link[0][1] + slide - link[0][3]
        if nsyms < 400000 and strsize < 64 << 20:
            st = rd(lv + symoff, nsyms * 16); strs = rd(lv + stroff, strsize)
            for i in range(len(st) // 16):
                strx, typ, sect, desc, value = struct.unpack("<IBBHQ", st[i * 16:i * 16 + 16])
                if typ & 0xe0 or (typ & 0x0e) != 0x0e or not value: continue
                e = strs.find(b"\0", strx); syms.append((value + slide, strs[strx:e].decode(errors="replace")))
    images.append((base, base + text[0][2], name or f"image@{base:x}", sorted(syms)))
seen = set()
for a, b, perms, off, path in maps:
    if "r" in perms and a not in seen:
        seen.add(a); macho(a)
images.sort()
elf = {}
nm = (sorted(glob.glob("/usr/bin/llvm-nm*")) or ["nm"])[-1]
def name(addr):
    for base, end, n, syms in images:
        if base <= addr < end:
            i = bisect.bisect_right(syms, (addr, "￿")) - 1
            return f"{os.path.basename(n)}: {syms[i][1]}+0x{addr - syms[i][0]:x}" if i >= 0 else f"{os.path.basename(n)}+0x{addr - base:x}"
    for a, b, perms, off, path in maps:
        if a <= addr < b:
            if not path.startswith("/"): return path or "anonymous memory"
            if path not in elf:
                t = []
                for l in subprocess.run([nm, "-n", "--defined-only", "-D", path], capture_output=True, text=True).stdout.splitlines() + subprocess.run([nm, "-n", "--defined-only", path], capture_output=True, text=True).stdout.splitlines():
                    p = l.split()
                    if len(p) == 3 and p[1] in "tTwW": t.append((int(p[0], 16), p[2]))
                elf[path] = sorted(set(t))
            first = min(x[0] for x in maps if x[4] == path); rel = addr - first; t = elf[path]
            i = bisect.bisect_right(t, (rel, "￿")) - 1
            return f"{os.path.basename(path)}: {t[i][1]}+0x{rel - t[i][0]:x}" if i >= 0 else f"{os.path.basename(path)}+0x{rel:x}"
    return "?"
out = subprocess.run(["gdb", "-p", str(pid), "-batch", "-ex", "set pagination off", "-ex", "thread apply all info registers x29 x30 sp pc"], capture_output=True, text=True).stdout
cur = None; regs = {}
for l in out.splitlines():
    m = re.match(r"Thread \d+ \(.*LWP (\d+)\)", l)
    if m: cur = int(m.group(1)); regs[cur] = {}
    m = re.match(r"(x29|x30|sp|pc)\s+(0x[0-9a-f]+)", l)
    if m and cur: regs[cur][m.group(1)] = int(m.group(2), 16)
for tid, r in sorted(regs.items()):
    try: sc = open(f"/proc/{pid}/task/{tid}/syscall").read().split()[0]
    except Exception: sc = "?"
    print(f"== thread {tid} (Linux system call {sc})")
    print(f"   {r.get('pc', 0):#x} {name(r.get('pc', 0))}")
    print(f"   {r.get('x30', 0):#x} {name(r.get('x30', 0) & 0xffffffffffff)}  (lr)")
    fp = r.get("x29", 0)
    for _ in range(depth):
        d = rd(fp, 16)
        if len(d) < 16: break
        nfp, lr = struct.unpack("<QQ", d); lr &= 0xffffffffffff
        if not lr: break
        print(f"   {lr:#x} {name(lr)}")
        if nfp <= fp: break
        fp = nfp
    # past the chain's end (Go's calls into libSystem end it): the words above that name code of the program itself
    d = rd(fp, 8 * 400); shown = 0
    for i in range(0, len(d) - 7, 8):
        v = struct.unpack("<Q", d[i:i + 8])[0]
        if 0x100000000 <= v < 0x100800000 and shown < 14:
            n = name(v)
            if "+0x" in n and "asmcgocall" not in n: print(f"   ~ {v:#x} {n}"); shown += 1
