#!/usr/bin/env python3
"""thumb2c.py -- mechanical translation of the decompilation's remaining Thumb
assembly to C, so that a host without an ARM CPU (the Mac test build) runs the
same code the console does.

Every instruction becomes one C statement over u32 registers, a u32 stack and
four flags; nothing is interpreted or simplified, so there is nothing to get
subtly wrong by judgement. The compiler removes the dead flags. On the 3DS the
original .s files are linked instead and this file compiles to nothing.

    thumb2c.py --decomp DIR --tree build/web/port-src --out port_asm.c
"""
import argparse, re, sys
from pathlib import Path

FILES = ['code_0802E57C.s', 'prank.s', 'shotzo.s', 'sub_0800F044.s']
VIA = {'_call_via_r1': ('r1', 1), '_call_via_r4': ('r4', 1), '_call_via_r2': ('r2', 2)}
ALIAS = {'sb': 'r9', 'sl': 'r10', 'fp': 'r11', 'ip': 'r12', 'r13': 'sp', 'r14': 'lr', 'r15': 'pc'}
LO = ['r%d' % i for i in range(13)] + ['lr']


def die(msg):
    sys.exit('thumb2c: ' + msg)


class Func:
    def __init__(self, name):
        self.name, self.body = name, []        # (label|None, op, args, line)


def parse(path):
    """Functions, plus {label: literal text} for the pools."""
    funcs, pool, cur, pending = [], {}, None, []
    for n, raw in enumerate(path.read_text().splitlines(), 1):
        line = raw.split('@')[0].strip()
        if not line or line.startswith(('.include', '.syntax', '.text', '.align')):
            continue
        m = re.match(r'thumb_func_start (\w+)', line)
        if m:
            cur = Func(m.group(1)); funcs.append(cur); continue
        m = re.match(r'(\w+):\s*(.*)$', line)
        if m:
            pending.append(m.group(1)); line = m.group(2).strip()
            if not line:
                continue
        m = re.match(r'\.4byte (\S+)', line)
        if m:
            for l in pending:
                pool[l] = m.group(1)
            if pending or m.group(1).startswith('_08'):
                pending = []
            continue
        if line.startswith('.'):
            die('%s:%d: directive %s' % (path.name, n, line))
        for l in pending:
            cur.body.append(('label', l, n))
        pending = []
        op, _, args = line.partition(' ')
        cur.body.append((op, args.strip(), n))
    return funcs, pool


def split_params(p):
    p = ' '.join(p.split())
    if p in ('', 'void'):
        return []
    out, depth, start = [], 0, 0
    for i, ch in enumerate(p):
        depth += (ch in '([') - (ch in ')]')
        if ch == ',' and not depth:
            out.append(p[start:i].strip()); start = i + 1
    return out + [p[start:].strip()]


def prototypes(tree, names):
    """name -> (returns value?, parameter count, narrow type or '' per parameter)"""
    out = {'memcpy': (True, 3, ['', '', ''])}
    files = sorted((tree / 'include').rglob('*.h')) + sorted((tree / 'src').rglob('*.c'))
    rx = re.compile(r'^(?!\s*(?:return|else|if)\b)(?:extern\s+)?((?:static\s+)?[A-Za-z_][\w \t\*]*?[\s\*])(\w+)'
                    r'\s*\(((?:[^();{}]|\((?:[^();{}]|\([^()]*\))*\))*)\)\s*(?:NORETURN\s*)?(;|\{|\n\{)', re.M)
    for f in files:
        for m in rx.finditer(f.read_text(errors='replace')):
            if m.group(2) not in names:
                continue
            ret = re.sub(r'\b(static|inline|extern|NAKED)\b', '', m.group(1)).strip()
            # A modern callee trusts its caller to have widened a narrow
            # argument; agbcc's callee did that itself. So the call widens it.
            ps = split_params(m.group(3))
            narrow = [next((t for t in q.replace('bool8', 'u8').replace('bool16', 'u16').split()
                            if t in ('u8', 's8', 'u16', 's16') and '*' not in q), '') for q in ps]
            sig = (ret != 'void', len(ps), narrow)
            old = out.setdefault(m.group(2), sig)
            if old[:2] != sig[:2]:
                die('%s: conflicting prototypes %s %s' % (m.group(2), old, sig))
    return out


def reg(a):
    a = a.strip()
    return ALIAS.get(a, a)


def val(a):
    a = a.strip()
    return '%su' % a[1:] if a.startswith('#') else reg(a)


def regs_read(op, args):
    """Registers an instruction reads; enough for r0-r3 liveness."""
    if op == 'label':
        return set()
    if op == 'bl':
        return None
    parts = [p.strip() for p in args.split(',')]
    found = [reg(x) for x in re.findall(r'\b(?:r1[0-5]|r[0-9]|sb|sl|fp|ip|sp|lr|pc)\b', args)]
    if op in ('push',):
        return set()                            # saving, not using
    if op in ('pop', 'b') or re.match(r'b(eq|ne|lt|gt|le|ge|ls|hi|hs|lo|mi|pl|cs|cc)$', op):
        return set()
    if op.startswith('str') or op in ('cmp', 'tst', 'cmn', 'bx'):
        return set(found)
    dst = reg(parts[0])
    if op in ('mov', 'movs', 'mvns') or op.startswith('ldr') or len(parts) == 3:
        return set(found[1:])
    return set(found)                           # two-operand form: rd is read too


def writes(op, args):
    if op in ('label', 'push', 'b', 'bx', 'cmp', 'tst', 'cmn', 'bl') or op.startswith(('str', 'b')) and op != 'bics':
        return set()
    if op == 'pop':
        return {reg(x) for x in expand(args)}
    return {reg(args.split(',')[0])}


def expand(lst):
    out = []
    for p in lst.strip('{}').split(','):
        p = p.strip()
        m = re.match(r'r(\d+)-r(\d+)$', p)
        out += ['r%d' % i for i in range(int(m.group(1)), int(m.group(2)) + 1)] if m else [reg(p)]
    return out


def successors(f):
    where = {b[1]: i for i, b in enumerate(f.body) if b[0] == 'label'}
    succ = []
    for i, (op, args, _) in enumerate(f.body):
        s = [] if op in ('b', 'bx') or (op == 'mov' and reg(args.split(',')[0]) == 'pc') else [i + 1]
        if op == 'b' or re.match(r'b(eq|ne|lt|gt|le|ge|ls|hi|hs|lo|mi|pl|cs|cc)$', op):
            s.append(where[args])
        if op == 'mov' and reg(args.split(',')[0]) == 'pc':
            s = [where[l] for l in f.table]
        succ.append([x for x in s if x < len(f.body)])
    return succ


def live_in(f, sigs):
    """Live registers before each instruction."""
    succ, live = successors(f), [set() for _ in f.body]
    changed = True
    while changed:
        changed = False
        for i in reversed(range(len(f.body))):
            op, args, _ = f.body[i]
            out = set().union(*[live[j] for j in succ[i]]) if succ[i] else set()
            if op == 'bl':
                n = VIA[args][1] if args in VIA else sigs[args][1] if args in sigs else 0
                new = (out - {'r0', 'r1', 'r2', 'r3'}) | set(LO[:min(4, n)])
                if args in VIA:
                    new.add(VIA[args][0])
            else:
                new = (out - writes(op, args)) | regs_read(op, args)
            if new != live[i]:
                live[i], changed = new, True
    return live


def returns_value(f):
    """agbcc pops the return address into r1 when r0 holds a result."""
    kinds = set()
    for a, b in zip(f.body, f.body[1:]):
        if b[0] == 'bx' and a[0] == 'pop':
            kinds.add({'r0': False, 'r1': True}[reg(b[1])])
    if len(kinds) > 1:
        die(f.name + ': mixed return styles')
    return kinds.pop() if kinds else None       # None: a leaf, `bx lr`


def label_addr(l):
    return '0x%su' % l[1:]


def translate(f, pool, sigs, syms):
    out = []
    w = out.append
    depth = low = 0
    for op, args, _ in f.body:                  # upper bound on the frame
        if op == 'push': depth += len(expand(args))
        if op == 'sub' and reg(args.split(',')[0]) == 'sp': depth += int(args.split('#')[1], 0) // 4
    ret, n, _ = sigs[f.name]
    params = ', '.join('u32 a%d' % i for i in range(n)) or 'void'
    w('%s %s(%s)\n{' % ('u32' if ret else 'void', f.name, params))
    w('    u32 r0 = 0, r1 = 0, r2 = 0, r3 = 0, r4 = 0, r5 = 0, r6 = 0, r7 = 0, r8 = 0, r9 = 0, r10 = 0, r11 = 0, r12 = 0, lr = 0;')
    w('    u32 S[%d], sp = (u32)&S[%d], N = 0, Z = 0, C = 0, V = 0;' % (depth + max(0, n - 4) + 1, depth))
    for i in range(n):
        w('    %s = a%d;' % (('r%d' % i) if i < 4 else 'S[%d]' % (depth + i - 4), i))

    def nz(r): return 'N = %s >> 31; Z = %s == 0;' % (r, r)

    for op, args, line in f.body:
        p = [x.strip() for x in re.split(r',(?![^\[]*\])', args)] if args else []
        if op == 'label':
            w('%s: ;' % args); continue
        c = None
        if op == 'push':
            rs = expand(args)
            c = 'sp -= %d; ' % (4 * len(rs)) + ' '.join('*(u32 *)(sp + %d) = %s;' % (4 * i, r) for i, r in enumerate(rs))
        elif op == 'pop':
            rs = expand(args)
            c = ' '.join('%s = *(u32 *)(sp + %d);' % (r, 4 * i) for i, r in enumerate(rs)) + ' sp += %d;' % (4 * len(rs))
        elif op == 'bx':
            c = 'return r0;' if ret else 'return;'
        elif op == 'b':
            c = 'goto %s;' % args
        elif op in COND:
            c = 'if (%s) goto %s;' % (COND[op], args)
        elif op == 'bl':
            if args in VIA:
                r, k = VIA[args]
                c = '((void (*)(%s))%s)(%s); r1 = r2 = r3 = 0xBAD0BAD0u;' % (
                    ', '.join(['u32'] * k), r, ', '.join(LO[:k]))
            else:
                rt, k, _ = sigs[args]
                a = [('(u32)(%s)' % sigs[args][2][i] if sigs[args][2][i] else '')
                     + (LO[i] if i < 4 else '*(u32 *)(sp + %d)' % (4 * (i - 4))) for i in range(k)]
                c = '%sCALL_%s(%s); r1 = r2 = r3 = 0xBAD0BAD0u;' % ('r0 = (u32)' if rt else '', args, ', '.join(a))
        elif op.startswith(('ldr', 'str')):
            t = {'': 'u32', 'b': 'u8', 'h': 'u16', 'sb': 's8', 'sh': 's16'}[op[3:]]
            r = reg(p[0])
            m = re.match(r'\[(.*)\]$', p[1])
            if m:
                q = [val(x) for x in m.group(1).split(',')]
                a = '*(%s *)(%s)' % (t, ' + '.join(q))
                c = ('%s = (u32)(s32)%s;' if t[0] == 's' else '%s = %s;') % (r, a) if op[0] == 'l' else '%s = (%s)%s;' % (a, t, r)
            else:
                lit = pool[p[1]]
                if lit.startswith('0x'): v = lit + 'u'
                elif re.match(r'_08[0-9A-F]{6}$', lit): v = label_addr(lit)
                else: v = 'A_' + lit; syms.add(lit)
                c = '%s = %s;' % (r, v)
        else:
            d = reg(p[0])
            if op == 'mov' and d == 'pc':
                c = 'switch (%s & ~1u) { %s default: PortMissingFunction("%s: jump table"); return%s; }' % (
                    reg(p[1]), ' '.join('case %s: goto %s;' % (label_addr(l), l) for l in sorted(set(f.table))),
                    f.name, ' r0' if ret else '')
            elif op in ('mov',): c = '%s = %s;' % (d, val(p[1]))
            elif op in ('add', 'sub'):
                a, b = (d, p[1]) if len(p) == 2 else (reg(p[1]), p[2])
                c = '%s = %s %s %s;' % (d, a, '+' if op == 'add' else '-', val(b))
            elif op in ('adds', 'subs', 'cmp', 'cmn', 'rsbs'):
                a, b = (d, val(p[1])) if len(p) == 2 else (reg(p[1]), val(p[2]))
                if op == 'rsbs': a, b = b, a
                if op in ('adds', 'cmn'):
                    fl = 'r = a + b; C = r < a; V = (~(a ^ b) & (a ^ r)) >> 31;'
                else:
                    fl = 'r = a - b; C = a >= b; V = ((a ^ b) & (a ^ r)) >> 31;'
                c = '{ u32 a = %s, b = %s, %s %s %s }' % (a, b, 'r;', fl + ' ' + nz('r'), '' if op[0] == 'c' else d + ' = r;')
            elif op == 'movs': c = '%s = %s; %s' % (d, val(p[1]), nz(d))
            elif op == 'mvns': c = '%s = ~%s; %s' % (d, val(p[1]), nz(d))
            elif op in ('ands', 'orrs', 'eors', 'bics', 'muls'):
                if len(p) == 3:
                    o = [val(x) for x in p[1:]]
                    if d not in o: die('%s:%d %s %s' % (f.name, line, op, args))
                    o.remove(d); b = o[0]
                else: b = val(p[1])
                c = '%s %s= %s%s; %s' % (d, {'ands': '&', 'orrs': '|', 'eors': '^', 'bics': '&', 'muls': '*'}[op],
                                       '~' if op == 'bics' else '', b, nz(d))
            elif op in ('lsls', 'lsrs', 'asrs'):
                a, b = (d, p[1]) if len(p) == 2 else (reg(p[1]), p[2])
                if b.startswith('#'):
                    k = int(b[1:], 0)
                    if not 0 < k < 32: die('%s:%d shift %s' % (f.name, line, args))
                    e = {'lsls': '%s << %d', 'lsrs': '%s >> %d', 'asrs': '(u32)((s32)%s >> %d)'}[op] % (a, k)
                    cy = '(%s >> %d) & 1' % (a, 32 - k if op == 'lsls' else k - 1)
                    c = 'C = %s; %s = %s; %s' % (cy, d, e, nz(d))
                else:                           # register shift; its carry is never used below
                    c = '%s = Port%s(%s, %s); C = 0xBAD; %s' % (d, op, a, reg(b), nz(d))
        if c is None:
            die('%s:%d: %s %s' % (f.name, line, op, args))
        w('    ' + c)
    w('}\n')
    return '\n'.join(out)


COND = {'beq': 'Z', 'bne': '!Z', 'blt': 'N != V', 'bge': 'N == V', 'bgt': '!Z && N == V', 'ble': 'Z || N != V',
        'bls': '!C || Z', 'bhi': 'C && !Z', 'bhs': 'C', 'bcs': 'C', 'blo': '!C', 'bcc': '!C', 'bmi': 'N', 'bpl': '!N'}


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--decomp', type=Path, required=True)
    ap.add_argument('--tree', type=Path, required=True)
    ap.add_argument('--out', type=Path, required=True)
    a = ap.parse_args()
    funcs, pool = [], {}
    for name in FILES:
        fs, pl = parse(a.decomp / 'asm' / name)
        funcs += fs; pool.update(pl)
        text = (a.decomp / 'asm' / name).read_text()
        for f in fs:
            f.table = []
            if any(op == 'mov' and reg(ar.split(',')[0]) == 'pc' for op, ar, _ in f.body):
                f.table = re.findall(r'^\t\.4byte (_08\w+) @ case', text, re.M)
    names = {f.name for f in funcs}
    called = {ar for f in funcs for op, ar, _ in f.body if op == 'bl' and ar not in VIA}
    lits = {v for v in pool.values() if re.match(r'[A-Za-z]', v)}
    sigs = prototypes(a.tree, names | called | lits)
    guessed = []
    for f in funcs:                             # what no C file mentions
        rv = returns_value(f)
        if f.name in sigs:
            if rv is not None and rv != sigs[f.name][0]:
                die('%s: C says %s, assembly says %s' % (f.name, sigs[f.name], rv))
            continue
        guessed.append(f)
    for _ in range(4):
        for f in guessed:
            live = live_in(f, sigs)[0] & {'r0', 'r1', 'r2', 'r3'}
            sigs[f.name] = (bool(returns_value(f)), max([int(x[1]) + 1 for x in live], default=0), [''] * 4)
    for f in funcs:                             # a caller must not use a void result
        live = live_in(f, sigs)
        for i, (op, ar, ln) in enumerate(f.body):
            if op == 'bl' and i + 1 < len(f.body):
                bad = live[i + 1] & ({'r1', 'r2', 'r3'} | (set() if ar not in VIA and sigs[ar][0] else {'r0'}))
                if bad: die('%s:%d: %s used after bl %s' % (f.name, ln, bad, ar))
        if len(live[0] & {'r0', 'r1', 'r2', 'r3'}) and max(int(x[1]) for x in live[0] & {'r0', 'r1', 'r2', 'r3'}) >= sigs[f.name][1]:
            die('%s reads more arguments than its prototype has: %s %s' % (f.name, live[0], sigs[f.name]))
    syms, bodies = set(), []
    for f in funcs:
        bodies.append(translate(f, pool, sigs, syms))
    addr = {}
    for m in re.finditer(r'^\s+0x0*([0-9a-f]{7,8})\s+(\w+)(?:\s*=.*)?$', (a.decomp / 'katam.map').read_text(), re.M):
        addr.setdefault(m.group(2), int(m.group(1), 16))
    o = ['/* Generated by port/core/tools/thumb2c.py -- do not edit. */',
         '#ifndef __3DS__ /* the console links the original assembly */', '#include "port/port.h"']
    protos = {}
    proto = lambda n: 'extern %s CALL_%s(%s) __asm__("%s");' % (
        'u32' if sigs[n][0] else 'void', n, ', '.join(['u32'] * sigs[n][1]) or 'void', n)
    # Deliberately no game headers: every callee is declared over plain words.
    # On a 32-bit target that is the same call.
    o.append('#define CALL_memcpy(a, b, c) memcpy((void *)(a), (const void *)(b), (c))')
    for n in sorted((called | names | (lits & set(sigs))) - {'memcpy'}):
        o.append(proto(n))
    for s in sorted(syms):
        if s in sigs: o.append('#define A_%s ((u32)CALL_%s)' % (s, s))
        elif s in ROMTABLES(a): o.append('extern const u32 T_%s[] __asm__("%s");\n#define A_%s ((u32)T_%s)' % (s, s, s, s))
        else: o.append('#define A_%s 0x%08Xu' % (s, addr[s]))
    o.append('static inline u32 Portlsls(u32 a, u32 n) { n &= 255; return n > 31 ? 0 : a << n; }')
    o.append('static inline u32 Portlsrs(u32 a, u32 n) { n &= 255; return n > 31 ? 0 : a >> n; }')
    o.append('static inline u32 Portasrs(u32 a, u32 n) { n &= 255; return (u32)((s32)a >> (n > 31 ? 31 : n)); }\n')
    o += bodies + ['#endif']
    a.out.write_text('\n'.join(o) + '\n')
    print('thumb2c: %d functions translated; %d signatures inferred: %s' % (
        len(funcs), len(guessed), ', '.join('%s%s/%d' % (f.name, '=' if sigs[f.name][0] else '', sigs[f.name][1]) for f in guessed)))


def ROMTABLES(a):
    """ROM function tables the port rebuilds as C arrays; same rule as gen_rom_data.py."""
    t = '\n'.join(p.read_text(errors='replace') for p in sorted((a.tree / 'include').rglob('*.h')))
    fn = set(re.findall(r'typedef[^;{}]*\(\s*\*\s*(\w+)\s*\)\s*\([^;]*\)\s*;', t))
    out = set(re.findall(r'\(\s*\*\s*(?:const\s+)?(\w+)\s*\[\s*\]\s*\)\s*\(', t))
    return out | {m.group(2) for m in re.finditer(r'extern\s+(?:const\s+)?(\w+)\s+(\w+)\s*\[\s*\]', t) if m.group(1) in fn}


if __name__ == '__main__':
    main()
