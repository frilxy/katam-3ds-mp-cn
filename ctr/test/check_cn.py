"""Check the embedded menu and game labels without a ROM or toolchain."""
import re
from pathlib import Path

src = Path(__file__).resolve().parents[1] / 'source'
ui = src / 'ui'
rows = (ui / 'zh.inc').read_text(encoding='utf8').splitlines()[1:]
codes = []
for row in rows:
    code, *cols = (int(x, 16) for x in re.findall(r'0x[0-9a-f]+', row))
    assert len(cols) == 12 and 0 < max(cols) < 4096, row
    assert row.endswith('// ' + chr(code)), row
    codes.append(code)
assert codes == sorted(set(codes)), 'Binary search requires unique, sorted glyphs'

def strings(text):
    return re.findall(r'"([^"\n]*)"', text)

needed = {ord(c) for p in src.rglob('*.[ch]') for s in strings(p.read_text(encoding='utf8'))
          for c in s if '\u3000' <= c <= '\uffef'}
assert needed == set(codes), 'Regenerate zh.inc: ' + ''.join(map(chr, sorted(needed ^ set(codes))))
cards = [strings(line) for line in (ui / 'ability_cn.h').read_text(encoding='utf8').splitlines()
         if line.strip().startswith('{"')]
assert len(cards) == 27
for title, *lines in cards:
    assert len(title) <= 3 or title == '复制能力', title
    assert 1 <= len(lines) <= 4, title
    for line in lines:
        assert len(line) <= 14 and all(ord(c) in needed or c in 'B+' for c in line), line
print(f'{len(codes)} glyphs, {len(cards)} ability cards: OK')
