#!/usr/bin/env python3
"""Mark every struct and union of the generated sources with PORT_ABI (platform/port/prelude.h).

The game's compiler gives each of them an alignment of 4 bytes, so its size is a multiple of 4. clang
uses the largest member only. `make -C port/core layout` compares the result with the original build.
usage: struct_rule.py <port-src>
"""
import pathlib, re, sys

HEAD = re.compile(r'\b(struct|union)(\s+(?!PORT_ABI)\w+)?(\s*(?:/\*[^*]*\*/|//[^\n]*\n)?\s*)\{')
count = 0


def mark(m):
    global count
    line = m.string[m.string.rfind('\n', 0, m.start()) + 1:m.start()]
    if '//' in line or line.lstrip().startswith(('*', '/*')):
        return m.group(0)
    count += 1
    return m.group(1) + ' PORT_ABI' + (m.group(2) or '') + m.group(3) + '{'


for path in sorted(pathlib.Path(sys.argv[1]).rglob('*.[ch]')):
    text = path.read_text()
    new = HEAD.sub(mark, text)
    if new != text:
        path.write_text(new)
if count < 300:
    sys.exit('struct_rule: only %d structs found' % count)
print('struct_rule: %d structs' % count)
