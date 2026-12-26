#!/usr/bin/env python3
"""Which parts of the game's code the tests ran, from the build of `make cover` and what EDGES=<folder> kept.
  cover.py <build>/cover <folder>                      functions that never ran, by file
  cover.py <build>/cover <folder> <function or file.c> ...   the lines of these where an edge never ran"""
import collections, glob, os, re, subprocess, sys

build, kept, wanted = sys.argv[1], sys.argv[2], sys.argv[3:]
wasm = build + '/katam-core.wasm'
listing = build + '/edges.txt'
if not os.path.exists(listing) or os.path.getmtime(listing) < os.path.getmtime(wasm):
    llvm = os.path.dirname(os.path.realpath(subprocess.check_output(['which', 'emcc'], text=True).strip()))
    tool = next(p for p in (llvm + '/llvm/bin/llvm-objdump', llvm + '/../libexec/llvm/bin/llvm-objdump') if os.path.exists(p))
    name = line = last = None
    calls, out = collections.Counter(), []
    p = subprocess.Popen([tool, '-d', '-l', '--no-show-raw-insn', wasm], stdout=subprocess.PIPE, text=True, errors='replace')
    for l in p.stdout:
        if m := re.match(r'[0-9a-f]+ <(\w+)>:', l): name = m[1]
        elif m := re.match(r'; (/.*):(\d+)', l): line = os.path.basename(m[1]) + ' ' + m[2]
        elif m := re.search(r'\ti32\.const\t(\d+)', l): last = int(m[1]); continue
        elif (m := re.search(r'\tcall\t(\d+)', l)) and last is not None: calls[m[1]] += 1; out.append((m[1], last, name, line))
        last = None
    hook = calls.most_common(1)[0][0]
    edges = sorted({(g, n, at) for c, g, n, at in out if c == hook})
    with open(listing, 'w') as f:
        for g, n, at in edges: f.write(f'{(g - edges[0][0]) // 4} {n} {at}\n')

ran = bytearray(0x80000)
for f in glob.glob(kept + '/*.bin'):
    a = open(f, 'rb').read()
    ran = bytearray(x | y for x, y in zip(ran, a))
names = collections.OrderedDict()
for l in open(listing):
    i, n, src, no = l.split()
    names.setdefault((src, n), []).append((int(no), ran[int(i)]))
if wanted:
    for (src, n), e in names.items():
        if n in wanted or src in wanted:
            miss = sorted({a for a, r in e if not r})
            print(f'{src} {n}: {sum(r for _, r in e)} of {len(e)} edges' + (', not: ' + ' '.join(map(str, miss)) if miss else ''))
else:
    by = collections.defaultdict(list)
    for (src, n), e in names.items():
        if not any(r for _, r in e): by[src].append(n)
    print('functions', len(names), 'never ran', sum(map(len, by.values())), '| edges', sum(map(len, names.values())), 'ran', sum(r for e in names.values() for _, r in e))
    for src, v in sorted(by.items()): print(src, len(v), ' '.join(v))
