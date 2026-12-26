#!/usr/bin/env python3
"""Compare every struct and union in the objects (3DS or wasm) with the original GBA build.

The decompilation's katam.elf is byte-identical to the ROM and carries the debug
info of the GBA compiler itself, so its sizes and offsets are ground truth.
usage: check_layout.py katam.elf file.o [file.o ...]
"""
import re, struct, subprocess, sys

READELF = '/opt/devkitpro/devkitARM/bin/arm-none-eabi-readelf'
DIE = re.compile(r'^\s*<(\d+)><([0-9a-f]+)>: Abbrev Number: (\d+)(?: \((\w+)\))?')
ATT = re.compile(r'^\s*<[0-9a-f]+>\s+(DW_AT_\w+)\s*:\s*(.*?)\s*$')
WANT = {'DW_AT_name', 'DW_AT_byte_size', 'DW_AT_data_member_location', 'DW_AT_type',
        'DW_AT_upper_bound', 'DW_AT_count', 'DW_AT_declaration', 'DW_AT_data_bit_offset',
        'DW_AT_bit_size', 'DW_AT_bit_offset'}
AGG = ('DW_TAG_structure_type', 'DW_TAG_union_type')

def num(s):
    s = s.strip()
    m = re.search(r'DW_OP_plus_uconst: (\d+)', s)
    if m: return int(m.group(1))
    m = re.match(r'(?:\(\w+\)\s*)?(0x[0-9a-f]+|\d+)', s)
    return int(m.group(1), 0) if m else None

def units(path):
    """yield {offset: (tag, attrs, children)} per compilation unit"""
    p = subprocess.Popen([READELF, '--debug-dump=info', '-W', path], stdout=subprocess.PIPE,
                         stderr=subprocess.DEVNULL, text=True, errors='replace')
    dies, stack, cur = {}, [], None
    for line in p.stdout:
        m = DIE.match(line)
        if m:
            depth, off, tag = int(m[1]), int(m[2], 16), m[4]
            if tag is None: cur = None; continue
            if depth == 0:
                if dies: yield dies
                dies, stack = {}, []
            cur = (tag, {}, [])
            dies[off] = cur
            del stack[depth:]
            if stack: stack[-1][2].append(cur)
            stack.append(cur)
            continue
        if cur is None: continue
        m = ATT.match(line)
        if m and m[1] in WANT:
            v = m[2]
            if m[1] == 'DW_AT_name':
                v = v.rsplit('): ', 1)[-1] if v.startswith('(') else v
            cur[1][m[1]] = v
    if dies: yield dies
    p.wait()

TAGS = {0x01: 'DW_TAG_array_type', 0x04: 'DW_TAG_enumeration_type', 0x0d: 'DW_TAG_member',
        0x0f: 'DW_TAG_pointer_type', 0x13: 'DW_TAG_structure_type', 0x16: 'DW_TAG_typedef',
        0x17: 'DW_TAG_union_type', 0x21: 'DW_TAG_subrange_type', 0x24: 'DW_TAG_base_type',
        0x26: 'DW_TAG_const_type', 0x35: 'DW_TAG_volatile_type'}
ATTRS = {0x37: 'DW_AT_count', 0x03: 'DW_AT_name', 0x0b: 'DW_AT_byte_size', 0x38: 'DW_AT_data_member_location',
         0x49: 'DW_AT_type', 0x2f: 'DW_AT_upper_bound', 0x3c: 'DW_AT_declaration', 0x0d: 'DW_AT_bit_size'}

def old_units(path):
    """the same as units(), for the linked GBA file: agbcc's DWARF 2 leaves out
    the terminator of each abbreviation table, which readelf refuses"""
    e = open(path, 'rb').read()
    shoff, = struct.unpack_from('<I', e, 32)
    shnum, shstr = struct.unpack_from('<HH', e, 48)
    sh = [struct.unpack_from('<10I', e, shoff + 40 * i) for i in range(shnum)]
    names = e[sh[shstr][4]:]
    sec = {names[s[0]:names.index(b'\0', s[0])].decode(): e[s[4]:s[4] + s[5]] for s in sh if s[1] != 8}
    yield from dwarf2(sec['.debug_info'], sec['.debug_abbrev'], b'')

def dwarf2(info, abb, strings):
    def uleb(b, p):
        r = sh_ = 0
        while True:
            c = b[p]; p += 1; r |= (c & 127) << sh_; sh_ += 7
            if c < 128: return r, p
    heads, q = [], 0
    while q + 11 <= len(info):
        ln, ver, ao, asz = struct.unpack_from('<IHIB', info, q)
        heads.append((q, ln, ver, ao)); q += 4 + ln
    ends = sorted({h[3] for h in heads} | {len(abb)})
    for start, ln, ver, ao in heads:
        assert ver == 2, ver
        stop, p, table = ends[ends.index(ao) + 1], ao, {}
        while p < stop:
            code, p = uleb(abb, p)
            if code == 0: continue
            tag, p = uleb(abb, p); kids = abb[p]; p += 1; at = []
            while True:
                a, p = uleb(abb, p); f, p = uleb(abb, p)
                if a == 0 and f == 0: break
                at.append((a, f))
            table[code] = (tag, kids, at)
        dies, stack, p, end = {}, [], start + 11, start + 4 + ln
        while p < end:
            off = p; code, p = uleb(info, p)
            if code == 0:
                if stack: stack.pop()
                continue
            tag, kids, at = table[code]; attrs = {}
            for a, f in at:
                if f in (0x0b, 0x0c, 0x11): v = info[p]; p += 1
                elif f in (0x05, 0x12): v, = struct.unpack_from('<H', info, p); p += 2
                elif f == 0x0e:
                    z, = struct.unpack_from('<I', info, p); p += 4
                    v = strings[z:strings.index(b'\0', z)].decode('latin1') if strings else z
                elif f in (0x01, 0x06, 0x13, 0x10): v, = struct.unpack_from('<I', info, p); p += 4
                elif f in (0x07, 0x14): v, = struct.unpack_from('<Q', info, p); p += 8
                elif f == 0x08: z = info.index(b'\0', p); v = info[p:z].decode('latin1'); p = z + 1
                elif f in (0x0d, 0x0f): v, p = uleb(info, p)
                elif f in (0x0a, 0x03, 0x04):
                    n = {0x0a: 1, 0x03: 2, 0x04: 4}[f]
                    size_ = int.from_bytes(info[p:p + n], 'little'); p += n
                    v = info[p:p + size_]; p += size_
                else: raise SystemExit(f'DWARF form {f:#x} not handled')
                if a in ATTRS:
                    if a == 0x38:
                        assert v[0] == 0x23, v
                        v = uleb(v, 1)[0]
                    if a == 0x49: v = f'<{start + v:x}>'
                    attrs[ATTRS[a]] = str(v)
            d = (TAGS.get(tag, hex(tag)), attrs, [])
            dies[off] = d
            if stack: stack[-1][2].append(d)
            if kids: stack.append(d)
        yield dies

def wasm_units(path):
    """the same for a wasm object compiled with -gdwarf-2"""
    e, p, sec = open(path, 'rb').read(), 8, {}
    def uleb(p):
        r = n = 0
        while True:
            c = e[p]; p += 1; r |= (c & 127) << n; n += 7
            if c < 128: return r, p
    while p < len(e):
        kind = e[p]; size_, p = uleb(p + 1); end = p + size_
        if kind == 0:
            n, p = uleb(p); sec[e[p:p + n].decode()] = e[p + n:end]
        p = end
    yield from dwarf2(sec['.debug_info'], sec['.debug_abbrev'], sec.get('.debug_str', b''))

def ref(dies, a):
    t = a.get('DW_AT_type')
    if not t: return None
    m = re.search(r'<(0x)?([0-9a-f]+)>', t)
    return dies.get(int(m[2], 16)) if m else None

def strip(dies, d):
    while d and d[0] in ('DW_TAG_typedef', 'DW_TAG_const_type', 'DW_TAG_volatile_type'):
        d = ref(dies, d[1])
    return d

def layout(dies, d, seen=0):
    """nested tuple describing size and member offsets; names kept for messages only"""
    d = strip(dies, d)
    if d is None or seen > 12: return ('void', 0)
    tag, a, kids = d
    if tag == 'DW_TAG_pointer_type': return ('ptr', 4)
    if tag == 'DW_TAG_array_type':
        dims = []
        for k in kids:
            if k[0] == 'DW_TAG_subrange_type':
                u = k[1].get('DW_AT_upper_bound') or ''
                n = num(u) if u else None
                c = k[1].get('DW_AT_count')
                dims.append(num(c) if c else (n + 1) % (1 << 32) if n is not None else 0)
        return ('array', tuple(dims), layout(dies, ref(dies, a), seen + 1))
    if tag in AGG:
        ms = []
        for k in kids:
            if k[0] != 'DW_TAG_member': continue
            o = k[1].get('DW_AT_data_member_location')
            bits = k[1].get('DW_AT_bit_size')
            ms.append((k[1].get('DW_AT_name', ''), (num(o) or 0) if o else 0,
                       ('bits', num(bits)) if bits else layout(dies, ref(dies, k[1]), seen + 1)))
        return ('agg', num(a.get('DW_AT_byte_size', '0')), tuple(ms))
    return ('scalar', num(a.get('DW_AT_byte_size', '0')))

def size(l):
    if l[0] == 'array':
        n = size(l[2])
        for x in l[1]: n *= x
        return n
    return l[1] if l[0] in ('agg', 'scalar', 'ptr') else 0

def diff(g, h, path, out):
    if g[0] == 'agg' and h[0] == 'agg':
        if g[1] != h[1]: out.append(f'{path}: size {g[1]} on GBA, {h[1]} here')
        if len(g[2]) != len(h[2]):
            out.append(f'{path}: {len(g[2])} members on GBA, {len(h[2])} here'); return
        for a, b in zip(g[2], h[2]):
            if a[2][0] == 'bits' and b[2][0] == 'bits':
                if a[2] != b[2]: out.append(f'{path}.{a[0]}: bit width differs')
            elif a[1] != b[1]: out.append(f'{path}.{a[0]}: offset {a[1]} on GBA, {b[1]} here')
            else: diff(a[2], b[2], f'{path}.{a[0]}', out)
    elif g[0] == 'array' and h[0] == 'array':
        if g[1] != h[1]: out.append(f'{path}: array {g[1]} on GBA, {h[1]} here')
        diff(g[2], h[2], path + '[]', out)
    elif size(g) != size(h): out.append(f'{path}: {size(g)} bytes on GBA, {size(h)} here')

def reader_of(path):
    return wasm_units if open(path, 'rb').read(4) == b'\0asm' else units

def collect(paths, reader=None):
    """name -> set of layouts; names are tags and the typedefs of unnamed types"""
    res = {}
    for p in paths:
        for dies in (reader or reader_of(p))(p):
            for d in dies.values():
                if d[0] in AGG and 'DW_AT_name' in d[1]: name, t = d[0][7:-5] + ' ' + d[1]['DW_AT_name'], d
                elif d[0] == 'DW_TAG_typedef':
                    t = ref(dies, d[1])
                    if not t or t[0] not in AGG or 'DW_AT_name' in t[1]: continue
                    name = 'typedef ' + d[1]['DW_AT_name']
                else: continue
                if 'DW_AT_declaration' in t[1] or 'DW_AT_byte_size' not in t[1]: continue
                res.setdefault(name, set()).add(layout(dies, t))
    return res

def main():
    gba, here = collect(sys.argv[1:2], old_units), collect(sys.argv[2:])
    bad = 0; same = 0
    for n in sorted(gba):
        if n not in here or n.split()[1][0] == '_': continue  # libc internals
        best = None
        for g in gba[n]:
            for h in here[n]:
                o = []; diff(g, h, n, o)
                if best is None or len(o) < len(best): best = o
        if best: bad += 1; print('\n'.join(best))
        else: same += 1
    missing = sorted(n for n in gba if n not in here)
    print(f'{same} types identical, {bad} different, {len(missing)} not in this build')
    if missing: print('not compared: ' + ', '.join(missing))
    return bad != 0

sys.exit(main())
