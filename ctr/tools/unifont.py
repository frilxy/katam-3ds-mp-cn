"""Build the 16px menu subset of GNU Unifont. Run after zh_font.py."""
import gzip
from pathlib import Path
import re
import sys

if len(sys.argv) != 2:
    sys.exit('usage: unifont.py unifont-16.0.04.hex.gz')
ui = Path(__file__).resolve().parents[1] / 'source/ui'
codes = [int(code, 16) for code in re.findall(r'^\{0x([0-9a-f]+),', (ui / 'zh.inc').read_text(encoding='utf8'), re.M)]
needed = set(codes)
if not needed or codes != sorted(needed):
    sys.exit('Regenerate zh.inc first')
cols = {}
with gzip.open(sys.argv[1], 'rt', encoding='ascii') as f:
    for line in f:
        code, bits = line.strip().split(':')
        cp = int(code, 16)
        if cp not in needed:
            continue
        if len(bits) != 64:
            sys.exit(f'Expected a 16x16 glyph: {code}')
        rows = [int(bits[i:i+4], 16) for i in range(0, 64, 4)]
        cols[cp] = [sum(((v >> (15-x)) & 1) << y for y, v in enumerate(rows)) for x in range(16)]
if missing := needed - cols.keys():
    sys.exit('Missing: ' + ''.join(chr(c) for c in sorted(missing)))
lines = ['// GNU Unifont 16.0.04 subset, SIL OFL 1.1; see ctr/romfs/unifont-ofl.txt. Order follows zh.inc.']
for cp in codes:
    lines.append('{' + ','.join(f'0x{k:x}' for k in cols[cp]) + '}, // ' + chr(cp))
(ui / 'zh16.inc').write_text('\n'.join(lines) + '\n', encoding='utf8')
