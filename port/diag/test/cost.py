#!/usr/bin/env python3
"""Counts the ARM instructions that diagnostics add to a frame.

usage: cost.py TOOL_PREFIX CORE_OBJECT TMP_DIR

Links cost_frames.c with the library's 3DS object code and steps through it with a small interpreter
for the instructions that occur there; an unknown one is an error, not a guess. The result is a count
of instructions, not of cycles: cache misses and the clock read (a system call) come on top.
"""
import bisect
import pathlib
import re
import struct
import subprocess
import sys

prefix, core, tmp = sys.argv[1], sys.argv[2], pathlib.Path(sys.argv[3])
here = pathlib.Path(__file__).resolve().parent
elf = tmp / "cost.elf"
subprocess.run([prefix + "gcc", "-std=gnu11", "-O2", "-march=armv6k", "-mtune=mpcore", "-mfloat-abi=hard", "-mtp=soft",
                "-D__3DS__", "-ffreestanding", "-fno-builtin", "-fno-tree-loop-distribute-patterns", "-nostdlib",
                "-Wl,-Ttext=0x100000", "-Wl,-esetup", "-Wl,--unresolved-symbols=ignore-all", "-Wl,--no-warnings",
                str(here / "cost_frames.c"), core, "-o", str(elf)], check=True)
text = subprocess.run([prefix + "objdump", "-d", "--no-show-raw-insn", str(elf)], capture_output=True, text=True, check=True).stdout
code, names = {}, {}
for line in text.splitlines():
    m = re.match(r"([0-9a-f]+) <(.+)>:", line)
    if m:
        names[m.group(2)] = int(m.group(1), 16)
    m = re.match(r"\s*([0-9a-f]+):\t([^\t@]+)\t?([^@]*)", line)
    if m:
        code[int(m.group(1), 16)] = (m.group(2).strip(), m.group(3).split(";")[0].strip())
mem = {}
d = elf.read_bytes()
phoff, = struct.unpack_from("<I", d, 28)
for i in range(struct.unpack_from("<H", d, 44)[0]):
    typ, off, addr, _, size, _, _, _ = struct.unpack_from("<8I", d, phoff + 32 * i)
    if typ == 1:
        for k in range(size):
            mem[addr + k] = d[off + k]

M = 0xFFFFFFFF
R = {("r%d" % i): i for i in range(16)}
R.update(sp=13, lr=14, pc=15, ip=12, fp=11, sl=10, r9=9, sb=9)
CONDS = "eq ne cs cc mi pl vs vc hi ls ge lt gt le hs lo".split()
OPS = ("strex ldrex ldrb ldrh ldrsh ldrsb ldrd ldr strb strh strd str ldmia ldmib ldmdb ldmda ldm stmia stmib stmdb stmda stm push pop "
       "add adc sub sbc rsb and orr eor bic mov mvn cmp cmn tst teq lsl lsr asr mul mla uxtb uxth clz blx bl bx b mcr mrc nop").split()


def split(name):
    """mnemonic -> (operation, sets flags, condition)"""
    for op in OPS:
        if name.startswith(op):
            rest = name[len(op):]
            for s in ("", "s"):
                if rest.startswith(s) and (rest[len(s):] in CONDS or rest == s):
                    return op, bool(s) or op in ("cmp", "cmn", "tst", "teq"), rest[len(s):]
    raise SystemExit("cost.py: unknown instruction " + name)


class Cpu:
    def __init__(self):
        self.r = [0] * 16
        self.n = self.z = self.c = self.v = 0
        self.count, self.where, self.d = 0, {}, {}

    def get(self, a, n=4):
        return int.from_bytes(bytes(mem.get(a + i, 0) for i in range(n)), "little")

    def put(self, a, v, n=4):
        for i in range(n):
            mem[a + i] = v >> (8 * i) & 255

    def ok(self, c):
        n, z, cy, v = self.n, self.z, self.c, self.v
        return {"": 1, "eq": z, "ne": not z, "cs": cy, "hs": cy, "cc": not cy, "lo": not cy, "mi": n, "pl": not n, "vs": v, "vc": not v,
                "hi": cy and not z, "ls": not cy or z, "ge": n == v, "lt": n != v, "gt": not z and n == v, "le": z or n != v}[c]

    def reg(self, name):
        i = R[name]
        return self.pc + 8 & M if i == 15 else self.r[i]

    def shift(self, v, kind, by):
        if kind == "lsl":
            return (v << by & M, v >> (32 - by) & 1 if 0 < by <= 32 else self.c)
        if kind == "lsr":
            return (v >> by, v >> (by - 1) & 1 if by else self.c)
        if kind == "asr":
            s = v - (1 << 32) if v >> 31 else v
            return (s >> min(by, 31) & M, s >> max(0, min(by, 32) - 1) & 1 if by else self.c)
        if kind == "ror":
            by &= 31
            return ((v >> by | v << 32 - by) & M, v >> (by - 1) & 1 if by else self.c)
        raise SystemExit("cost.py: unknown shift " + kind)

    def value(self, parts):
        """second operand: value, carry"""
        a = parts[0]
        v = int(a[1:], 0) & M if a[0] == "#" else self.reg(a)
        if len(parts) > 1:
            kind, by = parts[1].split()
            return self.shift(v, kind, int(by[1:], 0) if by[0] == "#" else self.reg(by) & 255)
        return v, self.c

    def address(self, s):
        m = re.fullmatch(r"\[([^\]]+)\](!?)(?:, (.+))?", s)
        p = [x.strip() for x in m.group(1).split(",")]
        base, off = self.reg(p[0]), 0

        def offset(q):
            neg = q[0].startswith("-") or q[0].startswith("#-")
            if q[0][0] == "#":
                return int(q[0][1:], 0)
            v = self.value([q[0].lstrip("-")] + q[1:])[0]
            return -v if neg else v
        if len(p) > 1:
            off = offset(p[1:])
        if m.group(3):
            self.r[R[p[0]]] = base + offset([x.strip() for x in m.group(3).split(",")]) & M
            return base
        if m.group(2):
            self.r[R[p[0]]] = base + off & M
        return base + off & M

    def flags(self, v, c=None, o=None):
        self.n, self.z = v >> 31, int(v == 0)
        self.c = self.c if c is None else int(c)
        self.v = self.v if o is None else int(o)

    def add(self, a, b, c, s):
        t = a + b + c
        if s:
            self.flags(t & M, t >> 32, (~(a ^ b) & (a ^ t)) >> 31 & 1)
        return t & M

    @staticmethod
    def reglist(s):
        out = []
        for x in s.strip("{} ").split(","):
            a, _, b = x.strip().partition("-")
            out += range(R[a], R[b or a] + 1)
        return out

    def step(self, owner):
        name, args = code[self.pc]
        self.count += 1
        self.where[owner] = self.where.get(owner, 0) + 1
        if name == "vldr" and args[0] == "d":           # a constant pair, stored with vstmia below
            reg, at = args.split(",", 1)
            a = self.address(at.strip())
            self.d[reg] = (self.get(a), self.get(a + 4))
            self.pc += 4
            return
        m = re.fullmatch(r"(\w+)!, \{(d\d+)\}", args) if name == "vstmia" else None
        if m:
            base = R[m.group(1)]
            for i, v in enumerate(self.d[m.group(2)]):
                self.put(self.r[base] + 4 * i, v)
            self.r[base] = self.r[base] + 8 & M
            self.pc += 4
            return
        op, s, cond = split(name)
        nxt = self.pc + 4
        if not self.ok(cond) or op == "nop":
            self.pc = nxt
            return
        if op in ("b", "bl", "bx", "blx"):
            t = args.split()[0]
            to = self.reg(t) if t in R else int(t, 16)
            if op in ("bl", "blx"):
                self.r[14] = nxt
            self.pc = to & ~1
            return
        if op == "mcr":
            self.pc = nxt
            return
        if op == "push" or op.startswith("stm"):
            if op == "push":
                base, regs, wb, op = 13, self.reglist(args), 1, "stmdb"
            else:
                b, l = args.split(",", 1)
                base, regs, wb = R[b.strip("!")], self.reglist(l), "!" in b
            a = self.r[base] - 4 * len(regs) * (op == "stmdb") + 4 * (op == "stmib")
            for i, x in enumerate(regs):
                self.put(a + 4 * i, self.r[x])
            if wb:
                self.r[base] = self.r[base] + 4 * len(regs) * (-1 if op == "stmdb" else 1) & M
        elif op == "pop" or op.startswith("ldm"):
            if op == "pop":
                base, regs, wb = 13, self.reglist(args), 1
            else:
                b, l = args.split(",", 1)
                base, regs, wb = R[b.strip("!")], self.reglist(l), "!" in b
            a = self.r[base] - 4 * len(regs) * (op == "ldmdb") + 4 * (op == "ldmib")
            if wb:
                self.r[base] = self.r[base] + 4 * len(regs) * (-1 if op == "ldmdb" else 1) & M
            for i, x in enumerate(regs):
                v = self.get(a + 4 * i)
                if x == 15:
                    nxt = v & ~1
                else:
                    self.r[x] = v
        elif op[:3] in ("ldr", "str"):
            at = args.index("[")
            regs = [x.strip() for x in args[:at].rstrip(", ").split(",")]
            size = {"b": 1, "h": 2}.get(op[3:4], 4)
            val = [self.reg(x) for x in regs]
            a = self.address(args[at:])
            if op == "strex":
                self.put(a, val[1])
                self.r[R[regs[0]]] = 0
            elif op[0] == "s":
                for i, v in enumerate(val):
                    self.put(a + 4 * i, v, size)
            else:
                for i, x in enumerate(regs):
                    v = self.get(a + 4 * i, size)
                    if op[3:] in ("sb", "sh"):
                        raise SystemExit("cost.py: signed load")
                    if R[x] == 15:
                        nxt = v & ~1
                    else:
                        self.r[R[x]] = v
        else:
            p = [x.strip() for x in re.split(r",\s*", args)]
            if op in ("cmp", "cmn", "tst", "teq", "mov", "mvn", "uxtb", "uxth", "clz"):
                a, rest = self.reg(p[0]) if op[0] in "ct" and op != "clz" else 0, p[1:]
            else:
                a, rest = (self.reg(p[1]), p[2:]) if len(p) > 2 and (p[1] in R) else (self.reg(p[0]), p[1:])
            v, c = self.value(rest)
            if op in ("lsl", "lsr", "asr"):
                res, c = self.shift(a, op, v & 255)
            elif op in ("add", "cmn"):
                res = self.add(a, v, 0, s)
            elif op == "adc":
                res = self.add(a, v, self.c, s)
            elif op in ("sub", "cmp"):
                res = self.add(a, ~v & M, 1, s)
            elif op == "sbc":
                res = self.add(a, ~v & M, self.c, s)
            elif op == "rsb":
                res = self.add(v, ~a & M, 1, s)
            else:
                res = {"and": a & v, "tst": a & v, "orr": a | v, "eor": a ^ v, "teq": a ^ v, "bic": a & ~v, "mov": v, "mvn": ~v & M,
                       "uxtb": v & 255, "uxth": v & 65535, "clz": 32 - v.bit_length(), "mul": a * v & M}[op]
            if s and op not in ("add", "adc", "sub", "sbc", "rsb", "cmp", "cmn"):
                self.flags(res, c)
            if op not in ("cmp", "cmn", "tst", "teq"):
                self.r[R[p[0]]] = res
        self.pc = nxt

    def call(self, name):
        """Runs a function; returns instructions in the library, clock reads, and r0."""
        self.count, self.where = 0, {}
        self.r[13], self.r[14], self.pc = 0x0F000000, 0xDEAD0000, names[name]
        reads = 0
        order = sorted((a, n) for n, a in names.items())
        starts = [a for a, _ in order]
        while self.pc != 0xDEAD0000:
            if self.pc == names["port_time"]:
                reads += 1
            if self.pc not in code:         # __aeabi_read_tp, which belongs to libctru: 3 instructions
                if self.pc != 0:
                    raise SystemExit("cost.py: jump to 0x%x" % self.pc)
                self.r[0] = 0x0E000000
                self.count += 3
                self.where["read_tp"] = self.where.get("read_tp", 0) + 3
                self.pc = self.r[14]
                continue
            self.step(order[bisect.bisect_right(starts, self.pc) - 1][1])
        own = sum(n for k, n in self.where.items() if k not in
                  ("common", "port_time", name, "memset", "memcpy") and not k.startswith("common"))
        return own, reads, self.r[0]


cpu = Cpu()
cpu.call("setup")
print("%-34s %12s %11s %6s" % ("ARM instructions in the library", "instructions", "clock reads", "words"))
for fn, what in (("one_timer", "timer start + stop"), ("one_count", "counter"), ("one_event", "event"),
                 ("frame_offline", "frame, offline"), ("frame_online", "frame, 2 players, 3 replays"),
                 ("frame_worst", "frame, 4 players, 12 replays")):
    before = cpu.call("written")[2]
    n, reads, _ = cpu.call(fn)
    after = cpu.call("written")[2]
    print("%-34s %12d %11d %6d" % (what, n, reads, after - before))
    # a frame's record: 5 words, one per timer and one per counter; a new counter adds one here
    expect = {"one_timer": 0, "one_count": 0, "one_event": 6, "frame_offline": 38, "frame_online": 48, "frame_worst": 87}[fn]
    if after - before != expect:
        raise SystemExit("cost.py: the calls wrote %d words instead of %d" % (after - before, expect))
