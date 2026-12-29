"""
rom_tables.py -- let the game use its own const data where the cartridge has it.

The game indexes some tables past their end and relies on what the cartridge has
there: the animation table at 0x083507F8 has 15 entries and is read with indices up
to 0x75, which land in the tables that follow it.  Compiled separately, something else
follows, and one such read put an animation loop into an endless one.

So every const object that is in the original program is used at its original address.
The definition stays, renamed: it gives the type and the size.  If it holds pointers, it
also supplies those: PortPatchRomTables() writes them into the ROM image at boot, because
a pointer to a function is not the same number here.  Everything else in the image stays
as it is on the cartridge.
"""

import re
import struct
from collections import defaultdict

SCALARS = {'u8', 's8', 'u16', 's16', 'u32', 's32', 'bool8', 'bool16', 'bool32', 'char', 'int', 'short'}
ROM_DATA = 0x082D0000  # code ends before this

RE_BLANK = re.compile(r'^#ifdef __cplusplus\n.*?^#(?:else|endif)[^\n]*|/\*.*?\*/|//[^\n]*|"(?:\\.|[^"\\\n])*"|\'(?:\\.|[^\'\\\n])*\'|^[ \t]*#(?:[^\\\n]|\\.|\\\n)*', re.S | re.M)
RE_STRUCT = re.compile(r'^(?:struct|union)\s+(\w+)\s*\{(.*?)^\}', re.M | re.S)


def symbols(elf):
    """{(object file, or None for a global, name): (address, size)} of the ROM's data,
    and the addresses of all functions."""
    d = elf.read_bytes()
    shoff, = struct.unpack_from('<I', d, 0x20)
    entsize, count = struct.unpack_from('<HH', d, 0x2E)
    out, functions = {}, set()
    for i in range(count):
        sh = shoff + i * entsize
        if struct.unpack_from('<I', d, sh + 4)[0] != 2:
            continue
        off, size, link = struct.unpack_from('<III', d, sh + 0x10)
        strings, = struct.unpack_from('<I', d, shoff + link * entsize + 0x10)
        obj = None
        for at in range(off, off + size, 16):
            name, value, length, info = struct.unpack_from('<IIIB', d, at)
            name = d[strings + name:d.index(b'\0', strings + name)].decode('latin1')
            if info & 15 == 4:
                obj = name
            elif info & 15 == 2:
                functions.add(value & ~1)
            elif ROM_DATA <= value < 0x09000000 and info & 15 != 2 and name[:1] not in ('$', '.', ''):
                out[obj if info >> 4 == 0 else None, name] = value, length
    return out, functions


def blank(text):
    """The same text with comments, strings, directives and what `#ifdef NONMATCHING`
    leaves out replaced by spaces."""
    def out(m):
        return re.sub(r'[^\n]', ' ', m[0])
    on, off = ('ifndef', 'ifdef') if '#undef NONMATCHING' in text else ('ifdef', 'ifndef')
    text = re.sub(r'^#%s NONMATCHING\b(?:(?!^#(?:if|else|endif)).)*^#else' % off, out, text, flags=re.S | re.M)
    text = re.sub(r'(?<=^#%s NONMATCHING\n)((?:(?!^#(?:if|else|endif)).)*)(^#else.*?^#endif)' % on,
                  lambda m: m[1] + out(re.match(r'(.*)', m[2], re.S)), text, flags=re.S | re.M)
    return RE_BLANK.sub(out, text)


def declarations(code):
    """(start, start of the initialiser or None, end) of every statement at file scope."""
    start = depth = 0
    init = None
    for m in re.finditer(r'[{};=()]', code):
        c, at = m[0], m.start()
        if c in '{(':
            depth += 1
        elif c in ')}':
            depth -= 1
            if c == '}' and depth == 0 and init is None and code[start:code.index('{', start)].rstrip().endswith(')'):
                start = at + 1  # a function
        elif depth == 0 and c == '=' and init is None:
            init = at
        elif depth == 0 and c == ';':
            yield at - len(code[start:at].lstrip()), init, at + 1
            start, init = at + 1, None


def apply(out, elf, rep):
    syms, functions = symbols(elf)
    rom = elf.with_name('baserom.gba').read_bytes()
    files = sorted((out / 'src').rglob('*.c')) + sorted((out / 'include').rglob('*.h'))
    texts = {p: p.read_text() for p in files}
    codes = {p: blank(t) for p, t in texts.items()}
    bodies = defaultdict(set)
    for c in codes.values():
        for m in RE_STRUCT.finditer(c):
            bodies[m[1]].add(m[2])

    def plain(kind, seen=()):
        """No pointers in it, however deep."""
        if kind in SCALARS:
            return True
        name = kind.split()[-1]
        if ' ' not in kind or name not in bodies or name in seen:
            return False
        for body in bodies[name]:
            if '*' in body or 'PTR32' in body or '(' in body.replace('__attribute__((', ''):
                return False
            for kind in re.findall(r'(?:^|[;{])\s*(?:const |volatile |unsigned |signed )*((?:struct |union )?\w+)\s', body):
                if kind not in ('struct', 'union') and not plain(kind, seen + (name,)):
                    return False
        return True

    def lookup(p, head):
        """(name, key) of the object a declaration declares, if the ROM has it."""
        for m in re.finditer(r'[A-Za-z_]\w*', re.sub(r'\[[^\]]*\]', lambda b: ' ' * len(b[0]), head)):
            name = m[0].removesuffix('__storage')  # cxxify's form of a struct that ends in an array
            for key in ((p.stem + '.o', name), (None, name)):
                if key in syms:
                    return m, key
        return None, None

    taken, exported, patches, made = {}, {}, [], defaultdict(list)

    def original(name, tag, addr):
        return '#undef %s\n#define %s (*(__typeof__(%s) *)0x%08Xu)\n' % (name, name, tag, addr)

    # Definitions first, so that declarations are only redirected where one exists.
    for p in files:
        if p.suffix != '.c':
            continue
        for start, init, end in declarations(codes[p]):
            if init is None:
                continue
            head = codes[p][start:init]
            m, key = lookup(p, head)
            if not m:
                continue
            name, at = m[0], m.start()
            addr, size = syms[key]
            kind = re.match(r'(?:(?:static|extern|const)\s+)*((?:struct |union )?\w+)', head)[1]
            storage = name.endswith('__storage')
            simple = '*' not in head and (all(map(plain, re.findall(r'struct \w+', head))) if storage else plain(kind))
            tag = 'PortRom_%08X' % addr
            text = texts[p][start:end]
            decl = text[:at] + tag + text[at + len(name):]
            decl = re.sub(r'^(?:(?:static|extern)\s+)*', 'static ' if simple else '', decl)
            if not simple and re.search(r'\b%s\b' % name, codes[p][init:end]):  # it points into itself
                first = 'extern ' + re.sub(r'^(?:(?:static|extern)\s+)*', '', text[:at] + tag + text[at + len(name):init - start]).rstrip()
                decl = first + ';\n' + original(name, tag, addr) + decl
            decl += '\n'
            if size and not storage:
                decl += '_Static_assert(sizeof(%s) == %d, "size on the GBA");\n' % (tag, size)
            made[p].append((start, end, decl + original(name, tag, addr)))
            taken[key] = simple
            if not re.match(r'(?:extern\s+)?static\b', head):
                exported[name] = key
            if not simple:
                patches.append((tag, addr))
            rep.bump('const objects used where the ROM has them')

    for p in files:
        for start, init, end in declarations(codes[p]):
            if init is not None:
                continue
            head = codes[p][start:end - 1]
            if not re.match(r'(?:extern|static)\b', head):
                continue
            m, key = lookup(p, head)
            if not m:
                m = next((m for m in re.finditer(r'[A-Za-z_]\w*', head) if m[0] in exported), None)
                key = m and exported[m[0]]
            if not m or key not in taken:
                continue
            # A static one keeps nothing: the definition further down brings its own type.
            addr = syms[key][0]
            tag = 'PortRom%s_%08X' % ('Type' if taken[key] else '', addr)
            text = texts[p][start:end]
            decl = re.sub(r'^(?:(?:static|extern)\s+)*', 'extern ', text[:m.start()] + tag + text[m.end():])
            made[p].append((start, end, decl + '\n' + original(m[0], tag, addr)))

    for p, edits in made.items():
        t = texts[p]
        for start, end, new in sorted(edits, reverse=True):
            t = t[:start] + new + t[end:].lstrip(' \t').removeprefix('\n')
        p.write_text(t)

    lines = ['/* Generated by tools/rom_tables.py: this build\'s function pointers for the ROM image. */',
             '#include "global.h"']
    lines += ['extern u32 %s[];' % tag for tag, _ in patches]
    lines += ['', 'static const struct { const u32 *from; u32 to; } sPointers[] = {']
    sizes = {a: s for a, s in syms.values()}
    words = 0
    for tag, addr in patches:
        for o in range(0, sizes[addr], 4):
            was, = struct.unpack_from('<I', rom, addr + o - 0x08000000)
            # The interrupt table also names code that the game copies to RAM.
            if was & 1 and was & ~1 in functions or 0x02000000 <= was < 0x04000000:
                lines.append('    { %s + %d, 0x%08Xu },' % (tag, o // 4, addr + o))
                words += 1
    lines += ['};', '', 'void PortPatchRomTables(void)', '{', '    u32 i;', '',
              '    for (i = 0; i < sizeof sPointers / sizeof *sPointers; i++)',
              '        *(u32 *)sPointers[i].to = *sPointers[i].from;', '}', '']
    (out / 'src' / 'port_rom_tables.c').write_text('\n'.join(lines))
    rep.bump('... pointers in them patched in at boot', words)

    # What the C files have in the ROM and still use from here.
    objs = {p.stem + '.o' for p in files if p.suffix == '.c'}
    done = set(re.findall(r'0x(08[0-9A-F]{6})u\)', ''.join(new for es in made.values() for _, _, new in es)))
    rest = sorted('%08X %s %s %d' % (a, k[0], k[1], s) for k, (a, s) in syms.items()
                  if k[0] in objs and '%08X' % a not in done)
    (out / 'ROM_TABLES_LEFT.txt').write_text('\n'.join(rest) + '\n')
    rep.bump('... static const objects not found in the C code (ROM_TABLES_LEFT.txt)', len(rest))
