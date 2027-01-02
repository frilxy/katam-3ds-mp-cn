#!/usr/bin/env python3
"""Check transparency in bannertool's finished flat CN HOME banner, not the input PNG."""
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'banner'))
from bannerfile import Broken, Reader, need, read_banner, read_cgfx
from view import texels


def check(data):
    cgfx, _ = read_banner(data)
    texture = read_cgfx(cgfx).texture  # also validates the single mesh/material/texture binding
    need((texture.width, texture.height, texture.format) == (256, 128, 4), 'expected 256x128 RGBA4')
    rows = texels(texture)
    alpha = [pixel[3] for row in rows for pixel in row]
    clear, solid = alpha.count(0), alpha.count(255)
    partial = len(alpha) - clear - solid
    need(all(not a for y, row in enumerate(rows) for x, (*_, a) in enumerate(row)
             if x in (0, 255) or y in (0, 127)), 'opaque pixels on the banner border')
    need(clear > len(alpha) // 4 and solid > len(alpha) // 4 and partial, 'expected a cut-out logo with soft edges')

    # Match the PICA commands of bannertool's flat template. RGBA4 alone does not enable blending.
    r = Reader(cgfx)
    model = r.table(0x1C, 'models')['COMMON']
    material, = r.table(model + 188, 'materials').values()
    need(r.u(material + 320, 3) == (0xE40100, 0x803F0100, 0x76760000),
         'expected SRC_ALPHA / ONE_MINUS_SRC_ALPHA blending')
    shader = r.to(material + 648, 'fragment shader')
    for stage, reg in enumerate((0xC0, 0xC8, 0xD0, 0xD8, 0xF0, 0xF8)):
        # First multiply primary by texture 0; subsequent stages pass through the previous result.
        source, command, operand, combine, _, scale = r.u(shader + 48 + 28 * stage, 6)
        expected = (0xE30, 1) if stage == 0 else (0xE1F, 0)
        need(command == (0x804F0000 | reg) and (source >> 16, combine >> 16) == expected
             and operand >> 12 == scale >> 16 == 0, f'unexpected alpha operation at stage {stage}')
    need(r.u(shader + 212, 2) == (0x10, 0xF0104), 'unexpected alpha test')
    print(f'RGBA4: {clear} transparent, {partial} translucent, {solid} opaque; source alpha blending OK')


if __name__ == '__main__':
    if len(sys.argv) != 2:
        raise SystemExit('usage: check_cn_banner.py BANNER.bnr')
    try:
        check(Path(sys.argv[1]).read_bytes())
    except Broken as error:
        raise SystemExit(f'{sys.argv[1]}: {error}')
