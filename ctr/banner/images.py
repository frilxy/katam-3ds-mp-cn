"""Make the flat banner and the icons of the logo."""
import picture

FLAT, MARGIN = (256, 128), 4
SKY = (120, 170, 240), (232, 240, 255)  # behind the icon, top left to bottom right


def icon(logo, size):
    """The whole logo in front of a sky."""
    edge = max(1, size // 12)
    small = picture.fitted(picture.without_specks(logo), size, size, (edge, edge, size - 2 * edge, size - 2 * edge))
    out = []
    for y, row in enumerate(small):
        out.append([])
        for x, (*colour, a) in enumerate(row):
            t, seen = (x + y) / (2 * size - 2), a / 255
            sky = [p + (q - p) * t for p, q in zip(*SKY)]
            out[-1].append(tuple(round(c * seen + s * (1 - seen)) for c, s in zip(colour, sky)))
    return out


def flat(logo):
    room = MARGIN, MARGIN, FLAT[0] - 2 * MARGIN, FLAT[1] - 2 * MARGIN
    return picture.fitted(logo, *FLAT, room)
