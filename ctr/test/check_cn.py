"""Check the embedded menu and game labels without a ROM or toolchain."""
import re
from pathlib import Path

src = Path(__file__).resolve().parents[1] / 'source'
ui = src / 'ui'
rows = [line for line in (ui / 'zh.inc').read_text(encoding='utf8').splitlines() if not line.startswith('//')]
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
assert needed <= set(codes), 'Regenerate zh.inc: ' + ''.join(map(chr, sorted(needed - set(codes))))

# The name validator uses the same set as the 12px face. Check the generated
# header against the glyphs, and the relay's copy against the header.
root = Path(__file__).resolve().parents[2]
header = (root / 'net/tag_han.h').read_text(encoding='utf8')
match = re.search(r'tag_han_bits\[\d+\] = \{(.*?)\};', header, re.S)
assert match, 'tag_han.h has no bitmap'
bits = bytes(int(x, 16) for x in re.findall(r'0x[0-9a-fA-F]{2}', match.group(1)))
assert len(bits) == (0x9fff - 0x4e00 + 1 + 7) // 8
han = {c for c in codes if 0x4e00 <= c <= 0x9fff}
from_bits = {0x4e00 + i for i in range(0x9fff - 0x4e00 + 1) if bits[i >> 3] >> (i & 7) & 1}
assert han == from_bits, 'Regenerate tag_han.h and zh.inc together'
server = (root / 'server/katam_server.py').read_text(encoding='utf8')
server_bits = server.split('# HAN_BITS_BEGIN', 1)[1].split('# HAN_BITS_END', 1)[0]
server_bits = bytes.fromhex(''.join(re.findall(r'"([0-9a-f]+)"', server_bits)))
assert server_bits == bits, 'Regenerate the relay copy with ctr/tools/zh_font.py'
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

print(f'{len(codes)} glyphs, {len(cards)} ability cards, {len(pages)} ending pages: OK')
