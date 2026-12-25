"""Write a HOME Menu banner model (CGFX): one rigid, textured, lit mesh that stands still.

The HOME Menu turns a banner about its vertical axis by itself, so nothing here is animated.
The structures and constants are those skyfloogle's pycgfx (MIT) writes for such a model,
with what consoles turned out to need: everything in the IMAG block starts on a multiple of
128 bytes, because the HOME Menu freezes on some textures that do not.
`make -f ctr/banner/Makefile same KNOWN=x.cgfx` rebuilds a file from its parts and compares.
"""
import struct

ALIGN = 128
LIMIT = 0x80000  # the HOME Menu has room for this much
RGBA4 = 4


class Part:
    """A structure in the file. Fields: bytes, a name (str), a Blob, another Part (which is
    written after this one), or To(part), which only points."""

    def __init__(self, *fields):
        self.fields = fields
        self.size = sum(8 if isinstance(f, Blob) else len(f) if isinstance(f, bytes) else 4 for f in fields)
        self.at = None


class Blob(bytes):
    """Pixels, vertices or indices, kept in the IMAG block; its field is a length and a pointer."""


class To:
    def __init__(self, part=None):
        self.part = part


def i(*values):
    return struct.pack("<%di" % len(values), *values)


def u(*values):
    return struct.pack("<%dI" % len(values), *values)


def f(*values):
    return struct.pack("<%df" % len(values), *values)


UNMOVED = f(1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0)  # a 3x4 matrix
STILL = f(1, 1, 1, 0, 0, 0, 0, 0, 0)  # scale, rotation, translation


def listing(*parts):
    return (i(len(parts)), Part(*parts)) if parts else (i(0, 0),)


def table(entries):
    """A dictionary: count, and a pointer to a Patricia tree the console looks names up in."""
    if not entries:
        return (i(0, 0),)
    names = list(entries)
    fields = [b"DICT", i(12 + 16 * (len(names) + 1), len(names))]
    for (bit, left, right), name in zip(patricia(names), [None, *names]):
        fields.append(struct.pack("<iHH", bit, left, right))
        fields += [i(0, 0)] if name is None else [name, entries[name]]
    return i(len(names)), Part(*fields)


def patricia(names):
    """(bit to test, node if clear, node if set) of the root and of each name's node."""
    top = 8 * max(len(n) for n in names) - 1
    keys = [0] + [int.from_bytes(n.encode("ascii"), "little") for n in names]
    nodes = [[top, 0, 0]] + [None] * len(names)

    def find(key, above=-1):
        parent, node = 0, nodes[0][1]
        while nodes[parent][0] > nodes[node][0] > above:
            parent, node = node, nodes[node][1 + (key >> nodes[node][0] & 1)]
        return parent, node

    for n in sorted(range(1, len(keys)), key=lambda n: -len(names[n - 1])):
        key = keys[n]
        bit = (key ^ keys[find(key)[1]]).bit_length() - 1
        parent, node = find(key, bit)
        nodes[n] = [bit, n, node] if not key >> bit & 1 else [bit, node, n]
        nodes[parent][1 + (key >> nodes[parent][0] & 1)] = n
    nodes[0][0] = -1
    return nodes


def assemble(*fields):
    """The whole file from the fields after the DATA block's header."""
    head = Part(b"CGFX", struct.pack("<HHi", 0xFEFF, 0x14, 0x5000000), i(0, 2), b"DATA", i(0), *fields)
    order, names, blobs, end = [], {}, {}, 0

    def place(part):
        nonlocal end
        part.at = end
        end += part.size
        order.append(part)
        for field in part.fields:
            if isinstance(field, Part):
                place(field)
            elif isinstance(field, str):
                names.setdefault(field, sum(map(len, names)) + len(names))
            elif isinstance(field, Blob) and field:
                blobs.setdefault(field, sum(len(b) + -len(b) % ALIGN for b in blobs))

    place(head)
    text = b"".join(n.encode("ascii") + b"\0" for n in names)
    text += bytes(-(end + len(text) + 8) % ALIGN)
    pixels = end + len(text) + 8
    out = bytearray()
    for part in order:
        for field in part.fields:
            here = len(out)
            if isinstance(field, Blob):
                out += i(len(field), pixels + blobs[field] - here - 4 if field else 0)
            elif isinstance(field, bytes):
                out += field
            elif isinstance(field, str):
                out += i(end + names[field] - here)
            else:
                to = field.part if isinstance(field, To) else field
                out += i(to.at - here if to else 0)
    data = b"".join(b + bytes(-len(b) % ALIGN) for b in blobs)
    out += text + b"IMAG" + i(len(data) + 8) + data
    struct.pack_into("<i", out, 0x0C, len(out))
    struct.pack_into("<i", out, 0x18, pixels - 8 - 0x14)
    return bytes(out)


NONE = To()  # a null pointer


def member(kind, path, name, what, offset, size, key, *rest):
    """One value an animation could drive. Nothing is animated, but models list them."""
    return Part(u(kind), path, name, what, i(offset, size, *key, 0), *rest)


def group(name, flags, kind, members, blends, timing):
    return Part(u(0x80000000), i(flags), name, i(kind), *table(members), *listing(*map(i, blends)), i(timing))


def animation_groups(name):
    seen = {
        "IsVisible": member(0x10000000, "IsVisible", NONE, NONE, 0xD4, 1, (0, 6, 1), i(0)),
        "Meshes[0].IsVisible": member(0x01000000, "Meshes[0].IsVisible", "0", NONE, 0x24, 1, (0, 7, 0), i(0)),
    }
    bones = {bone: member(0x40000000, bone, bone, NONE, 0, 0, (0, 0, 0), bone, i(0)) for bone in (ROOT, name)}
    own = f'Materials["{name}"].'
    values = {}
    colours = ["Emission", "Ambient", "Diffuse", "Specular0", "Specular1"] + [f"Constant{n}" for n in range(6)]
    for n, colour in enumerate(colours):
        path = own + "MaterialColor." + colour
        values[path] = member(0x08000000, path, name, "MaterialColor", 16 * n, 16, (0, 1, n), name, i(0))
    path = own + "TextureMappers[0].Texture"
    values[path] = member(0x20000000, path, name, "TextureMappers[0]", 8, 4, (1, 3, 0), name, i(0))
    for n, (what, *place) in enumerate((("Scale", 16, 8, 2), ("Rotate", 24, 4, 3), ("Translate", 28, 8, 2))):
        what = "TextureCoordinators[0]." + what
        values[own + what] = member(0x80000000, own + "FragmentOperation." + what, name,
                                    "TextureCoordinators[0]", *place[:2], (place[2], 5, n), name, i(0))
    path = own + "FragmentOperation.BlendOperation.BlendColor"
    values[path] = member(0x04000000, path, name, "FragmentOperation.BlendOperation", 4, 16, (0, 4, 0), name, i(0))
    return {
        "VisibilityAnimation": group("VisibilityAnimation", 0, 3, seen, [0], 0),
        "SkeletalAnimation": group("SkeletalAnimation", 1, 1, bones, [8], 1),
        "MaterialAnimation": group("MaterialAnimation", 0, 2, values, [3, 7, 5, 2], 1),
    }


def material(name, texture):
    """Texture times light. Half of the light comes from everywhere, so that no side goes black."""
    colours = [(0, 0, 0, 0), (.5, .5, .5, 1), (1, 1, 1, 1), (1, 1, 1, 0), (0, 0, 0, 0), (0, 0, 0, 1)] + [(0, 0, 0, 0)] * 5
    coordinates = i(0, 0, 0, 0) + f(1, 1, 0, 0, 0) + i(0) + UNMOVED
    mapper = Part(
        u(0x80000000), i(0),
        Part(u(0x20000004), b"TXOB", i(0x5000000), "", i(0, 0), name, To(texture)),
        NONE,
        u(0, 0x1008E, 0xFF000000, 0x809F0081, 0, 3, 0, 0, 0, 0, 0, 0, 0, 0), i(0x38))
    mapper.fields = (*mapper.fields[:3], Part(u(0x80000000), To(mapper), i(0), f(0, 0, 0, 0)), *mapper.fields[4:])
    # Colour stages: the texture, then times the light, then four that pass it on.
    stages = [(0x0030, 0x0030, 0xC0, 1, 1), (0x00F1, 0x0FFF, 0xC8, 1, 0)]
    stages += [(0x0FFF, 0x0FFF, at, 0, 0) for at in (0xD0, 0xD8, 0xF0, 0xF8)]
    pixels = Part(
        f(0, 0, 0, 0), i(0, 0, 0, 0, 0, 0), Part(i(0, 0, 0, 0, 0, 0)),
        b"".join(struct.pack("<iHHIihhihh", 0, rgb, alpha, 0x804F0000 | at, 0, mix, mix_alpha, 0, 0, 0)
                 for rgb, alpha, at, mix, mix_alpha in stages),
        u(0x8070, 0xF0104, 0xFF000000, 0xF00FD, 0, 0x200E0, 0x400, 0x201C3))
    return Part(
        u(0x08000000), b"MTOB", i(0x6000000), name, i(0, 0), i(1, 0, 0),
        b"".join(f(*c) for c in colours), b"".join(bytes(int(v * 255) for v in c) for c in colours), i(0),
        i(0, 2), f(0), u(2, 0x10040),  # back faces are not drawn
        i(3), u(0x41, 0x10107, 0x3000000, 0x80126),  # depth test
        i(1), f(0, 0, 0, 1), u(0xE40100, 0x803F0100, 0x01010000, 0, 0xFF000000, 0),  # opaque
        u(0, 0xD0105, 0, 0xF0106),
        i(1), coordinates * 3,
        mapper, i(0, 0, 0),
        Part(u(0x80000001), b"SHDR", i(0x5000000), "", i(0, 0), "DefaultShader", i(0)),
        pixels, i(0, 0, 0, 0, 0),
        # Hashes of the settings; the console only compares them between materials.
        u(0, 0, 0, 0xBC21F5CA, 0, 0, 0, 0, 0, 0x2CBA1C7B, 0, 0, 0), i(0))


def shape(name, positions, normals, uvs, indices):
    low = [min(p[k] for p in positions) for k in range(3)]
    high = [max(p[k] for p in positions) for k in range(3)]
    box = Part(u(0x80000000), f(*((a + b) / 2 for a, b in zip(low, high))), f(1, 0, 0, 0, 1, 0, 0, 0, 1),
               f(*(b - a for a, b in zip(low, high))))

    def stream(usage, rows):
        data = Blob(b"".join(f(*row) for row in rows))
        return Part(i(0x40000001, usage, 0, 0, 0), data, i(0, 0, 0x1406, len(rows[0])), f(1), i(0))

    faces = Part(i(0x1403), bytes((0, 1, 0, 0)), Blob(struct.pack("<%dH" % len(indices), *indices)), i(0, 0, 0, 0, 0, 0, 0))
    # The second bone carries the mesh; that is no skinning.
    drawing = Part(*listing(i(1)), i(0), *listing(Part(*listing(faces), *listing(i(0)), i(0, 0))))
    return Part(u(0x10000001), b"SOBJ", i(0), name, i(0, 0), i(0), box, f(0, 0, 0), *listing(drawing), i(0),
                *listing(stream(0, positions), stream(1, normals), stream(4, uvs)), i(0))


ROOT = "Scene root"


def skeleton(name, lift):
    root = Part(ROOT, i(0x41, 0, -1), NONE, NONE, NONE, NONE, STILL, UNMOVED * 3, i(0, 0, 0))
    leaf = Part(name, i(0x1DC, 1, 0), To(root), NONE, NONE, NONE, f(1, 1, 1, 0, 0, 0, 0, lift, 0), UNMOVED * 3, i(0, 0, 0))
    root.fields = (*root.fields[:3], To(leaf), *root.fields[4:])
    return Part(u(0x2000000), b"SOBJ", i(0), "", i(0, 0), *table({ROOT: root, name: leaf}), To(root), i(0, 0))


def model(name, texture, lift, *mesh):
    both = f"{name}_{name}"
    whole = Part(NONE)
    drawn = Part(u(0x1000000), b"SOBJ", i(0), both, i(0, 0), i(0, 0), To(whole), struct.pack("<BBH", 1, 0, 0xFFFF),
                 bytes(72), "")
    whole.__init__(
        u(0x40000092), b"CMDL", i(0x7000000), "COMMON", i(0, 0), i(1, 0, 0, 0), *table(animation_groups(name)),
        STILL, UNMOVED * 2, *listing(drawn), *table({name: material(name, texture)}), *listing(shape(both, *mesh)),
        i(0, 0), i(1, 0, 0), skeleton(name, lift))
    return whole


def highlight():
    """A lookup table for highlights. The material uses none, but the file has always had one."""
    curve = [(n / 256) ** (800 / 101) for n in range(256)]
    words = [u(min(int(v * 0x1000), 0xFFF) | min(int((w - v) * 0x800), 0x7FF) << 12)
             for v, w in zip(curve, curve[1:] + curve[-1:])]
    write = bytes((0xC8, 1, 0xFF, 7))
    return Blob(b"".join(half[0] + write + b"".join(half[1:]) + bytes(4) for half in (words[:128], words[128:])))


def light():
    """White, from the viewer's side."""
    return Part(u(0x400000A2), b"CFLT", i(0x6000000), "TheLight", i(0, 0), i(1, 0, 0, 0), i(0, 0), STILL, UNMOVED * 2,
                i(1, 0), f(*[1] * 16), bytes([255] * 16), f(0, 0, -1), i(0, 0, 0, 0), u(0x3F000, 0x80000), i(0))


def write(name, width, height, pixels, lift, positions, normals, uvs, indices, texture_format=RGBA4, curve=None):
    """The file. pixels: as texture() returns them; lift: how far the model is above the origin."""
    image = Part(i(height, width), Blob(pixels), i(0, 0, 0, 0))
    texture = Part(u(0x20000011), b"TXOB", i(0x5000000), name, i(0, 0),
                   i(height, width, 0, 0, 1, 0, 0, texture_format), image)
    lookup = Part(u(0x80000000), "", i(1), Blob(curve or highlight()))
    lookups = Part(u(0x4000000), b"LUTS", i(0x4000000), "LutSet", i(0, 0), *table({name: lookup}))
    lights = Part(i(0), *listing(Part(i(0), "TheLight", i(0))))
    scene = Part(u(0x800000), b"CENV", i(0x6000000), "Scene", i(0, 0), i(0, 0), *listing(lights), i(0, 0))
    none = i(0, 0)
    return assemble(
        *table({"COMMON": model(name, texture, lift, positions, normals, uvs, indices)}),
        *table({name: texture}), *table({"LutSet": lookups}), none, none, none,
        *table({"TheLight": light()}), none, *table({"Scene": scene}), none * 6)


# Within a tile of 8x8 texels, bits of x and y alternate, x first.
TILE = [(m & 1 | m >> 1 & 2 | m >> 2 & 4, m >> 1 & 1 | m >> 2 & 2 | m >> 3 & 4) for m in range(64)]


def texture(width, height, rgb):
    """rgb[y][x] = (r, g, b) as opaque RGBA4 texels in the GPU's order."""
    out = bytearray()
    for ty in range(0, height, 8):
        for tx in range(0, width, 8):
            for x, y in TILE:
                r, g, b = rgb[ty + y][tx + x]
                out += bytes((b & 0xF0 | 15, r & 0xF0 | g >> 4))
    return bytes(out)
