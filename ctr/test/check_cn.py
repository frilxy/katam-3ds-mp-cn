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
large = (ui / 'zh16.inc').read_text(encoding='utf8').splitlines()[1:]
assert len(large) == len(codes), 'Regenerate zh16.inc after zh.inc'
for code, row in zip(codes, large):
    cols = [int(x, 16) for x in re.findall(r'0x[0-9a-f]+', row)]
    assert len(cols) == 16 and 0 < max(cols) <= 0xffff, row
    assert row.endswith('// ' + chr(code)), '16px glyph index mismatch: ' + row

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

# These overlays advance by three bytes per character; a stray ASCII byte
# would misalign the rest of a caption, even if every glyph is available.
for name in ('story_cn.c', 'minigame_cn.c', 'pause_map_cn.c'):
    for s in strings((ui / name).read_text(encoding='utf8')):
        if not s.isascii():
            assert all(ord(c) in needed and len(c.encode()) == 3 for c in s), (name, s)

story = (ui / 'story_cn.c').read_text(encoding='utf8')
pages = re.findall(r'^\s*\{(\d+), (\d+), (\d+), \{("[^}]+)\}\}', story, re.M)
assert len(pages) == 7
for half, top, height, text in pages:
    lines = strings(text)
    assert int(top) + int(height) <= 160 and 1 <= len(lines) <= 3
    assert 16 * (len(lines) - 1) + 12 <= int(height) - 2
    assert all(len(line) * 12 <= 2 * int(half) - 8 for line in lines), text

print(f'{len(codes)} glyphs at 12px and 16px, {len(cards)} ability cards, {len(pages)} ending pages: OK')
