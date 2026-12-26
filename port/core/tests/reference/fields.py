#!/usr/bin/env python3
"""Names for the game's memory: build/reference/fields.json.

Takes the variables from the symbol table of the original program and their types from its
headers, compiled once with debug information and read back through gdb.
"""
import json
import os
import re
import subprocess
from pathlib import Path

R = Path(__file__).resolve().parents[4]
OUT = R / 'build/reference'
GAME = R / 'third_party/katam'
TOOL = os.environ.get('DEVKITARM', '/opt/devkitpro/devkitARM') + '/bin/arm-none-eabi-'
CC = [TOOL + 'gcc', '-mthumb', '-g', '-w', '-fno-short-enums', '-std=gnu99', '-fgnu89-inline', '-DMODERN=1',
      '-I', str(GAME / 'include'), '-x', 'c', '-c', '-', '-o']


# Structures that live in task memory, not in a variable.
STRUCTS = ['struct Object', 'struct ObjectBase', 'struct EffectObject', 'struct Sprite', 'struct Task']


def run(args, text=None):
    return subprocess.run(args, input=text, capture_output=True, text=True, cwd=GAME, env={**os.environ, 'TMPDIR': str(OUT)})


def variables():
    rows = [l.split() for l in run([TOOL + 'nm', '-n', str(GAME / 'katam.elf')]).stdout.splitlines()]
    rows = [(int(a, 16), n) for a, _, n in (r for r in rows if len(r) == 3) if a[:2] in ('02', '03') and n[0] not in '$.']
    ends = sorted({a for a, _ in rows} | {0x02040000, 0x03008000})
    size = dict(zip(ends, ends[1:]))
    seen, out = set(), []
    for a, n in rows:
        if a in seen or a not in size:
            continue
        seen.add(a)
        out.append([n, a, min(size[a], (0x02040000 if a < 0x03000000 else 0x03008000)) - a])
    return out


def compile_types(names):
    """An object file with one pointer to each variable. Leaves out names without a declaration."""
    inc = GAME / 'include'
    heads = sorted(str(p.relative_to(inc)) for p in inc.rglob('*.h'))
    heads = [h for h in heads if not h.startswith('constants') and 'flash' not in h]
    names = list(names)
    while True:
        text = '#include "global.h"\n' + ''.join('#include "%s"\n' % h for h in heads)
        text += ''.join('%s *s_%s;\n' % (s, s[7:]) for s in STRUCTS)
        first = text.count('\n') + 1
        text += ''.join('__typeof__(%s) *t_%s;\n' % (n, n) for n in names)
        p = run(CC + [str(OUT / 'types.o')], text)
        if p.returncode == 0:
            return names
        bad = {int(m) - first for m in re.findall(r'<stdin>:(\d+):\d+: error', p.stderr)}
        bad = {b for b in bad if 0 <= b < len(names)}
        if not bad:
            raise SystemExit(p.stderr[:2000])
        names = [n for i, n in enumerate(names) if i not in bad]


def gdb(commands):
    script = OUT / 'types.gdb'
    script.write_text('set width 0\nset pagination off\n' + ''.join('echo @@%s\\n\n%s\n' % c for c in commands))
    out = run([TOOL + 'gdb', '-batch', '-nx', '-x', str(script), str(OUT / 'types.o')]).stdout
    return dict(s.split('\n', 1) for s in out.split('@@')[1:])


def layout(text):
    """[[offset, size, name, type, [count, stride]...]] of the fields of a structure."""
    stack = []
    for raw in text.splitlines():
        m = re.match(r'^/\*(.*?)\*/(.*)$', raw)
        if not m or 'total size' in raw or 'XXX' in raw:
            m = None
        body = (m[2] if m else raw).strip()
        nums = [int(x, 0) for x in re.findall(r'0x[0-9a-f]+|\d+', re.sub(r':\s*\d+', '', m[1]))] if m else []
        if len(nums) == 1:  # a member of a union: only its size is given
            nums = [stack[-1]['at'], nums[0]] if stack else []
        if body.endswith('{'):
            stack.append({'at': nums[0] if len(nums) == 2 else 0, 'size': nums[-1] if nums else 0, 'f': []})
        elif body.startswith('}'):
            inner = stack.pop()
            name = re.sub(r'\W.*', '', body[1:].strip())
            if not stack:
                return inner['f']
            stack[-1]['f'] += [[o, s, name + '.' + n if name else n, k, d] for o, s, n, k, d in inner['f']]
        elif len(nums) == 2 and stack:
            d = re.match(r'^(.*?)\(?\**\s*(\w+)((?:\[\d+\])*)(\)\(.*\))?(?:\s*:\s*\d+)?;$', body)
            if not d:
                continue
            kind = 'fn' if d[4] else 'ptr' if '*' in body else d[1].strip()
            dims, strides, size = [int(x) for x in re.findall(r'\[(\d+)\]', d[3])], [], nums[1]
            for x in dims:
                size //= max(x, 1)
                strides.append([x, size])
            stack[-1]['f'].append([nums[0], size, d[2], kind, strides])
    return []


def main():
    OUT.mkdir(parents=True, exist_ok=True)
    rows = variables()
    known = compile_types([n for n, _, _ in rows if re.match(r'^[A-Za-z_]\w*$', n)])
    kinds = gdb([(n, 'whatis *t_' + n) for n in known])
    kinds = {n: k.replace('type = ', '').strip() for n, k in kinds.items()}
    todo = {m for k in kinds.values() for m in re.findall(r'(?:struct|union) \w+', k)} | set(STRUCTS)
    out = {}
    while todo:
        names = sorted(todo)
        sizes = gdb([(s, 'print sizeof(%s)' % s) for s in names])
        bodies = gdb([(s, 'ptype /o ' + s) for s in names])
        for s in names:
            m = re.search(r'= (\d+)', sizes.get(s, ''))
            out[s] = {'size': int(m[1]) if m else 0, 'fields': layout(bodies.get(s, '')) if m else []}
        todo = {f[3] for s in names for f in out[s]['fields'] if re.match(r'(struct|union) \w+$', f[3])} - set(out)
    out = {s: v for s, v in out.items() if v['fields']}
    (OUT / 'fields.json').write_text(json.dumps({'variables': [[n, a, s, kinds.get(n, '')] for n, a, s in rows], 'structs': out}))
    print('%d variables, %d with a type, %d structures' % (len(rows), len(kinds), len(out)))


main()
