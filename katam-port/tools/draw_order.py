"""Random draws in the cartridge's order.

C leaves open in which order the operands of + and the arguments of a call are worked out,
and compilers differ.  In the original program:

  (Rand16() & A) + (Rand16() & B)   draws twice, then uses the second value for both halves
  f(Rand16() & A, Rand16() & B)     draws once for each argument, from left to right

Both were read in its machine code at every place below.  They are written out here so that
every compiler gives that result.  A statement with several draws that is neither rewritten
nor known to have a fixed order ends the generation.
"""
import re
import sys

import rom_tables

RE_DRAW = re.compile(r'\b(?:Rand16|Rand32|RandLessThan3|RandLessThan|RandomFunction)\s*\(')

# Two draws in one sum: how many there are in each file.
RE_SUM = re.compile(r'\(Rand16\(\) & (\w+)\)((?: \+ 0xF)?) \+ \(Rand16\(\) & (\w+)\)')
SUMS = {'code_0800ECAC_2.c': 1, 'code_0806F780.c': 26}
RE_OR = re.compile(r'\(\(Rand16\(\) & 0x1F\) \+ 0x10\) \| \(\(\(Rand16\(\) & 0x1F\) \+ 0x10\) << 8\)')
ORS = {'code_0800ECAC_2.c': 1}
# Calls with several draws as arguments: the start of the call, and how many there are.
CALLS = {
    'code_0802B4A8.c': ('sub_0802CE64(', 1),
    'gobbler.c': ('sub_080E625C(', 1),
    'kirby.c': ('sub_08098E54(', 5),
    'subgames.c': ('sub_081341B0(', 4),
}
# Several draws in a fixed order: a comma operator, or declarations one after the other.
CHECKED = {
    ('dark_meta_knight.c', 'u16 r = (Rand32(), Rand16())'),
    ('subgames.c', 'u16 a = Rand16() & 7, b = Rand16() & 7'),
    ('subgames.c', 'u32 a = Rand16() & 0xF, b = Rand32() & 0xF'),
}
SECOND = 'gRngVal >> 16'
RE_WRITTEN_OUT = re.compile(r'\(Rand32\(\), Rand32\(\), ')


def closing(code, i):
    """The index of the bracket that closes the one at i."""
    depth = 0
    for j in range(i, len(code)):
        depth += (code[j] in '([{') - (code[j] in ')]}')
        if not depth:
            return j
    sys.exit('draw_order: unbalanced brackets')


def arguments(code):
    """Start and end of each argument in the text between the brackets of a call."""
    out, depth, start = [], 0, 0
    for i, ch in enumerate(code):
        depth += (ch in '([{') - (ch in ')]}')
        if ch == ',' and not depth:
            out.append((start, i))
            start = i + 1
    return out + [(start, len(code))]


def call(name, text, start, count):
    """Move the draws of each such call into variables, in the order of its arguments."""
    done, at = 0, 0
    while True:
        code = rom_tables.blank(text)
        at = code.find(start, at)
        if at < 0:
            break
        end = closing(code, at + len(start) - 1)
        inner = text[at + len(start):end]
        if len(RE_DRAW.findall(code[at:end])) < 2:
            at = end
            continue
        if code[end + 1] != ';' or code[:at].rstrip()[-1] not in ';{}:':
            sys.exit('draw_order: %s: %s is not a statement of its own' % (name, start))
        names = []

        def draw(m):
            names.append('draw%d' % len(names))
            return names[-1]

        # Rand16() is the upper half of the new value, Rand32() all of it.
        kinds = re.findall(r'Rand(?:16|32)\(\)', inner)
        parts = arguments(rom_tables.blank(inner))
        if any(len(RE_DRAW.findall(inner[a:b])) > 1 for a, b in parts):
            sys.exit('draw_order: %s: two draws in one argument of %s' % (name, start))
        inner = re.sub(r'Rand(?:16|32)\(\)', draw, inner)
        new = '{ ' + ' '.join('u32 %s = %s;' % x for x in zip(names, kinds)) + ' ' + start + inner + '); }'
        text = text[:at] + new + text[end + 2:]
        at += len(new)
        done += 1
    if done != count:
        sys.exit('draw_order: %s: %d calls of %s with several draws, not %d' % (name, done, start, count))
    return text


def statements(code):
    """(offset, text) of each piece that ends at a sequence point: statements, and the
    conditions of if, while and switch."""
    stack, start = [], 0
    for i, ch in enumerate(code):
        cut = False
        if ch in '([':
            head = re.search(r'\b(if|while|switch|for)\s*$', code[max(0, i - 12):i])
            stack.append(ch if not head else 'h')
        elif ch in ')]':
            if stack and stack.pop() == 'h':
                cut = True
        elif ch == '{':
            # ({ ... }) starts over inside, and its value is one operand outside.
            stack.append(ch)
            cut = True
        elif ch == '}':
            if stack:
                stack.pop()
            cut = True
        elif ch == ';':
            cut = True
        if cut:
            yield start, code[start:i + 1]
            start = i + 1


def check(name, text):
    code = rom_tables.blank(text)
    bad = []
    for at, st in statements(code):
        rest = RE_WRITTEN_OUT.sub('(', st)
        written = len(RE_WRITTEN_OUT.findall(st))
        if len(RE_DRAW.findall(rest)) + written < 2:
            continue
        plain = ' '.join(st.split()).rstrip(' ;')
        if (name, plain) not in CHECKED:
            bad.append('%s:%d: %s' % (name, code.count('\n', 0, at) + 1, plain[:160]))
    return bad


def apply(out, rep):
    bad, sums, calls = [], dict(SUMS), dict(CALLS)
    ors = dict(ORS)
    for p in sorted((out / 'src').rglob('*.c')) + sorted((out / 'include').rglob('*.h')):
        text = old = p.read_text()
        if p.name in sums:
            text, n = RE_SUM.subn(lambda m: '(Rand32(), Rand32(), ((%s) & %s)%s + ((%s) & %s))'
                                  % (SECOND, m[1], m[2], SECOND, m[3]), text)
            if n != sums.pop(p.name):
                sys.exit('draw_order: %s: %d sums of two draws' % (p.name, n))
            rep.bump('sums of two random draws written out', n)
        if p.name in ors:
            text, n = RE_OR.subn('(Rand32(), Rand32(), (((%s) & 0x1F) + 0x10) | ((((%s) & 0x1F) + 0x10) << 8))'
                                 % (SECOND, SECOND), text)
            if n != ors.pop(p.name):
                sys.exit('draw_order: %s: %d ORs of two draws' % (p.name, n))
            rep.bump('sums of two random draws written out', n)
        if p.name in calls:
            start, count = calls.pop(p.name)
            text = call(p.name, text, start, count)
            rep.bump('calls with several random draws written out', count)
        bad += check(p.name, text) if p.name != 'random.h' else []
        if text != old:
            p.write_text(text)
    if sums or ors or calls:
        sys.exit('draw_order: files missing: %s' % ', '.join([*sums, *ors, *calls]))
    if bad:
        sys.exit('draw_order: several random draws in one statement; read the order in the original\'s '
                 'machine code and add it to tools/draw_order.py:\n  ' + '\n  '.join(bad))
