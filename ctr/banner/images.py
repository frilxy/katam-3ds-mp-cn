"""Make the flat banner and the icons of the logo."""
import picture

FLAT, MARGIN = (256, 128), 4
SKY = (120, 170, 240), (232, 240, 255)  # behind the icon, top left to bottom right
INITIAL = 42, 18, 232  # left, top and side of the square around the big first letter, in a logo 600 wide


def icon(logo, size):
    """The first letter: at this size the whole logo cannot be read."""
    left, top, side = (round(n * len(logo[0]) / 600) for n in INITIAL)
    clear = (0, 0, 0, 0)
    cut = [[logo[y][x] if y < len(logo) and x < len(logo[0]) else clear for x in range(left, left + side)]
           for y in range(top, top + side)]
    small = picture.resized([[(r * a / 255, g * a / 255, b * a / 255, a) for r, g, b, a in row] for row in cut], size, size)
    out = []
    for y, row in enumerate(small):
        out.append([])
        for x, (*colour, a) in enumerate(row):
            t, seen = (x + y) / (2 * size - 2), min(max(a / 255, 0), 1)
            sky = [p + (q - p) * t for p, q in zip(*SKY)]
            out[-1].append(tuple(min(max(round(c + s * (1 - seen)), 0), 255) for c, s in zip(colour, sky)))
    return out


def flat(logo):
    room = MARGIN, MARGIN, FLAT[0] - 2 * MARGIN, FLAT[1] - 2 * MARGIN
    return picture.fitted(logo, *FLAT, room)
