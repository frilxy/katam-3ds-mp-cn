"""Read a banner (CBMD) or a banner model (CGFX) back from its bytes, checking every pointer,
count, name, size and alignment on the way. A malformed one freezes the HOME Menu, and nothing
but a console shows a banner, so this shares no code with the writer (cgfx.py).
Layouts: 3dbrew's CBMD, CGFX and BCWAV pages, and pycgfx's cgfx.hexpat.
"""
import math
import struct
from types import SimpleNamespace

CGFX_LIMIT = 0x80000
TEXTURE_ALIGN = 128  # the HOME Menu has frozen at remainders of 32, 48, 96 and 112
SECONDS = 3
SIDES = (8, 16, 32, 64, 128, 256, 512, 1024)
FORMATS = {1: 3, 2: 2, 3: 2, 4: 2}  # RGB8, RGBA5551, RGB565, RGBA4: bytes a texel. RGBA8 shows wrong.
KINDS = ("models textures lookups materials shaders cameras lights fogs scenes bone_animations "
         "material_animations visibility_animations camera_animations light_animations emitters").split()


class Broken(Exception):
    pass


def need(true, what):
    if not true:
        raise Broken(what)


class Reader:
    def __init__(self, data):
        self.data = data
        self.names = []

    def u(self, at, count=1):
        need(0 <= at and at + 4 * count <= len(self.data) and at % 4 == 0, f"a field at {at:#x} is outside the file")
        values = struct.unpack_from("<%dI" % count, self.data, at)
        return values[0] if count == 1 else values

    def f(self, at, count):
        self.u(at, count)
        return struct.unpack_from("<%df" % count, self.data, at)

    def to(self, at, what, empty=False):
        """Follow the pointer at `at`; they count from their own place."""
        step = self.u(at)
        if step == 0:
            need(empty, f"{what}: null pointer at {at:#x}")
            return None
        target = at + step - (step >> 31 << 32)
        need(0 <= target < len(self.data), f"{what}: the pointer at {at:#x} leaves the file")
        return target

    def name(self, at, what, empty=False):
        start = self.to(at, what, empty)
        if start is None:
            return None
        end = self.data.find(b"\0", start)
        need(end >= 0 and end - start < 256, f"{what}: the name at {start:#x} does not end")
        text = self.data[start:end]
        need(all(32 <= c < 127 for c in text), f"{what}: the name at {start:#x} is not text")
        self.names.append(text.decode())
        return self.names[-1]

    def magic(self, at, word, what):
        need(self.data[at:at + 4] == word, f"{what}: {word.decode()} expected at {at:#x}")

    def listed(self, at, what):
        count = self.u(at)
        need(count < 0x1000, f"{what}: {count} entries")
        first = self.to(at + 4, what, empty=count == 0)
        return [self.to(first + 4 * n, what) for n in range(count)]

    def numbers(self, at, what):
        count = self.u(at)
        first = self.to(at + 4, what, empty=count == 0)
        return [self.u(first + 4 * n) for n in range(count)]

    def table(self, at, what):
        """{name: place}. Every name must be found by the search the console does."""
        count = self.u(at)
        start = self.to(at + 4, what, empty=count == 0)
        need(count or start is None, f"{what}: an empty table with a pointer")
        if not count:
            return {}
        self.magic(start, b"DICT", what)
        need(self.u(start + 4) == 12 + 16 * (count + 1) and self.u(start + 8) == count, f"{what}: the table's size")
        nodes = []
        for n in range(count + 1):
            node = start + 12 + 16 * n
            left, right = struct.unpack_from("<HH", self.data, node + 4)
            need(max(left, right) <= count, f"{what}: the search tree leaves the table")
            nodes.append((self.u(node), left, right, self.name(node + 8, what) if n else "",
                          self.to(node + 12, what) if n else None))
        for n, (*_, name, _) in enumerate(nodes[1:], 1):
            key = int.from_bytes(name.encode(), "little")
            before, here = nodes[0], nodes[0][1]
            for _ in range(count + 1):
                if before[0] <= nodes[here][0]:
                    break
                before, here = nodes[here], nodes[here][1 + (key >> nodes[here][0] & 1)]
            need(here == n, f"{what}: looking up {name!r} finds another entry")
        need(len({node[3] for node in nodes}) == count + 1, f"{what}: a name appears twice")
        return {node[3]: node[4] for node in nodes[1:]}


def read_cgfx(data):
    """The model: triangles (corners into the lists), positions, normals, uvs, bones and texture."""
    r = Reader(data)
    need(len(data) >= 0x94 and len(data) <= CGFX_LIMIT, f"the CGFX has {len(data)} bytes; {CGFX_LIMIT} is the most")
    r.magic(0, b"CGFX", "header")
    need(struct.unpack_from("<HH", data, 4) == (0xFEFF, 0x14), "header: byte order or size")
    need(r.u(0x0C) == len(data), "header: the file's size")
    need(r.u(0x10) == 2, "header: two blocks expected")
    r.magic(0x14, b"DATA", "header")
    images = 0x14 + r.u(0x18)
    r.magic(images, b"IMAG", "header")
    need(images + r.u(images + 4) == len(data), "the IMAG block's size")
    blobs = []

    def blob(at, what, align=TEXTURE_ALIGN):
        size, start = r.u(at), r.to(at + 4, what)
        need(size and images + 8 <= start and start + size <= len(data), f"{what}: outside the IMAG block")
        need(start % align == 0, f"{what}: starts {start % align} bytes past a multiple of {align}")
        blobs.append((start, start + size, what))
        return data[start:start + size]

    def head(at, word, what):
        r.magic(at + 4, word, what)
        need(r.u(at + 16) == 0, f"{what}: unexpected user data")
        return r.name(at + 12, what, empty=True) or ""

    top = {kind: r.table(0x1C + 8 * n, kind) for n, kind in enumerate(KINDS)}
    need(list(top["models"]) == ["COMMON"], "one model named COMMON expected")
    for kind in KINDS:
        need(not kind.endswith("animations") or not top[kind], f"{kind}: the HOME Menu does the turning")

    textures = {}
    for name, at in top["textures"].items():
        need(head(at, b"TXOB", "texture") == name and r.u(at) == 0x20000011, "texture: name or type")
        height, width, _, _, levels, _, _, kind = r.u(at + 24, 8)
        need(kind in FORMATS, f"texture: format {kind}")
        need(width in SIDES and height in SIDES and levels == 1, f"texture: {width}x{height}, {levels} levels")
        image = r.to(at + 56, "texture")
        need(r.u(image, 2) == (height, width), "texture: two different sizes")
        texels = blob(image + 8, "texture")
        need(len(texels) == width * height * FORMATS[kind], "texture: bytes and size differ")
        textures[name] = SimpleNamespace(width=width, height=height, format=kind, data=texels)

    lookups = {}
    for name, at in top["lookups"].items():
        need(head(at, b"LUTS", "lookups") == name, "lookups: name")
        for part, place in r.table(at + 24, "lookups").items():
            lookups[name, part] = blob(place + 12, "lookup table", 4)
    for at in top["lights"].values():
        head(at, b"CFLT", "light")
    for at in top["scenes"].values():
        head(at, b"CENV", "scene")
        for lights in r.listed(at + 32, "scene"):
            for light in r.listed(lights + 4, "scene"):
                need(r.name(light + 4, "scene") in top["lights"], "scene: a light that is not there")

    model = top["models"]["COMMON"]
    need(head(model, b"CMDL", "model") == "COMMON", "model: name")
    for name, at in r.table(model + 40, "animation groups").items():
        for path, one in r.table(at + 16, name).items():
            for field in (4, 8, 12):
                r.name(one + field, path, empty=True)
        r.numbers(at + 24, name)
    meshes, shapes = r.listed(model + 180, "meshes"), r.listed(model + 196, "shapes")
    materials = r.table(model + 188, "materials")
    need(r.f(model + 48, 9) == (1, 1, 1, 0, 0, 0, 0, 0, 0), "model: moved")

    lift, turns, bones = 0, True, {}
    if r.u(model) & 0x80:
        bone_list = r.to(model + 224, "skeleton")
        r.magic(bone_list + 4, b"SOBJ", "skeleton")
        bones = r.table(bone_list + 24, "bones")
        places = list(bones.values())
        need(r.to(bone_list + 32, "skeleton") == places[0], "skeleton: the root is not its first bone")
        for n, (name, at) in enumerate(bones.items()):
            number, parent = r.u(at + 8, 2)
            need(r.name(at, "bone") == name and number == n, "bone: name or number")
            links = [r.to(at + field, "bone", empty=True) for field in (16, 20, 24, 28)]
            need(all(link in (None, *places) for link in links), "bone: a link leaves the skeleton")
            need(links[0] == (None if parent == 0xFFFFFFFF else places[parent] if parent < n else 0), "bone: parent")
            pose = r.f(at + 32, 9)
            need(pose[:7] == (1, 1, 1, 0, 0, 0, 0) and pose[8] == 0, "bone: turned or moved")
            need(r.u(at + 212) in (0, 5), "bone: billboard mode")
            turns = turns and r.u(at + 212) == 0  # mode 5 always faces the viewer
            lift += pose[7]  # one below the other

    for name, at in materials.items():
        need(head(at, b"MTOB", "material") == name, "material: name")
        used = r.u(at + 360)
        mappers = [r.to(at + 628 + 4 * n, "material", empty=True) for n in range(4)]
        need(used == 1 and [m is not None for m in mappers] == [True, False, False, False], "material: one texture expected")
        reference = r.to(mappers[0] + 8, "material")
        r.magic(reference + 4, b"TXOB", "material")
        need(r.name(reference + 24, "material") in textures, "material: a texture that is not there")
        need(r.to(reference + 28, "material", empty=True) in (None, top["textures"][r.names[-1]]),
             "material: points to another texture")
        need(r.to(r.to(mappers[0] + 12, "sampler") + 4, "sampler") == mappers[0], "sampler: does not point back")
        r.magic(r.to(at + 644, "material") + 4, b"SHDR", "shader")
        slots = r.to(r.to(at + 648, "material") + 40, "material", empty=True)
        for n in range(6 if slots else 0):
            slot = r.to(slots + 4 * n, "material", empty=True)
            if slot is not None:
                one = r.to(slot + 8, "material")
                key = r.name(one + 4, "material"), r.name(one + 8, "material")
                need(key in lookups, "material: a lookup table that is not there")

    need(len(meshes) == len(shapes) == len(materials) == len(textures) == 1, "one mesh, shape, material, texture expected")
    mesh, shape = meshes[0], shapes[0]
    r.magic(mesh + 4, b"SOBJ", "mesh")
    r.magic(shape + 4, b"SOBJ", "shape")
    need(r.u(mesh + 24, 2) == (0, 0) and r.to(mesh + 32, "mesh") == model, "mesh: shape, material or owner")
    streams = {}
    for at in r.listed(shape + 56, "vertices"):
        kind = r.u(at)
        if kind == 0x40000001:
            usage, (form, parts) = r.u(at + 4), r.u(at + 36, 2)
            raw = blob(at + 20, f"vertex data {usage}")
            need(form == 0x1406 and 0 < parts < 5 and len(raw) % (4 * parts) == 0, f"vertex data {usage}: format or length")
            streams[usage] = list(struct.iter_unpack("<%df" % parts, raw))
        elif kind == 0x40000002:
            stride = r.u(at + 36)
            raw = blob(at + 20, "vertex data", 4)  # bannertool's flat model works like this
            need(stride and len(raw) % stride == 0, "vertex data: length")
            for one in r.listed(at + 40, "vertex data"):
                form, parts, _, skip = r.u(one + 36, 4)
                need(form == 0x1406 and skip + 4 * parts <= stride, "vertex data: format")
                streams[r.u(one + 4)] = [struct.unpack_from("<%df" % parts, raw, n + skip) for n in range(0, len(raw), stride)]
        else:
            need(kind == 0x80000000, f"vertex data: type {kind:#x}")
    need({0, 4} <= set(streams), "positions or texture coordinates are missing")
    need(len({len(rows) for rows in streams.values()}) == 1, "vertex data of different lengths")
    need(all(math.isfinite(v) for rows in streams.values() for row in rows for v in row), "a vertex is not a number")
    corners = []
    for drawing in r.listed(shape + 44, "drawing"):
        need(all(b < max(len(bones), 1) for b in r.numbers(drawing, "drawing")), "drawing: a bone that is not there")
        need(r.u(drawing + 8) == 0, "drawing: skinning")
        for primitive in r.listed(drawing + 12, "drawing"):
            for at in r.listed(primitive, "corners"):
                form = r.u(at)
                need(form in (0x1401, 0x1403), "corners: format")
                raw = blob(at + 8, "corners")
                letter, wide = {0x1401: ("B", 1), 0x1403: ("H", 2)}[form]
                need(len(raw) % wide == 0, "corners: length")
                corners += struct.unpack("<%d%s" % (len(raw) // wide, letter), raw)
    need(corners and len(corners) % 3 == 0, "corners: not in threes")
    need(max(corners) < len(streams[0]), "corners: past the last vertex")
    blobs.sort()
    need(all(a[1] <= b[0] for a, b in zip(blobs, blobs[1:])), "two pieces of data overlap")
    return SimpleNamespace(
        name=next(iter(textures)), texture=next(iter(textures.values())), lift=lift, turns=turns, positions=streams[0],
        normals=streams.get(1), uvs=streams[4], corners=corners, lookups=lookups, blobs=blobs, names=r.names)


def unpacked(data):
    """LZ11. Returns the bytes and how many were read."""
    need(data[:1] == b"\x11", "the model is not packed as LZ11")
    size = int.from_bytes(data[1:4], "little")
    need(size <= CGFX_LIMIT, f"the CGFX has {size} bytes; {CGFX_LIMIT} is the most")
    out, at = bytearray(), 4
    try:
        while len(out) < size:
            flags = data[at]
            at += 1
            for bit in range(7, -1, -1):
                if len(out) >= size:
                    break
                if not flags >> bit & 1:
                    out.append(data[at])
                    at += 1
                    continue
                more = {0: 1, 1: 2}.get(data[at] >> 4, 0)
                word = int.from_bytes(data[at:at + 2 + more], "big")
                length = (word >> 12 & (0xFF, 0xFFFF)[more - 1]) + (0x11, 0x111)[more - 1] if more else (word >> 12) + 1
                back = (word & 0xFFF) + 1
                need(back <= len(out), "the packed model refers to bytes before its start")
                at += 2 + more
                for _ in range(length):
                    out.append(out[-back])
    except IndexError:
        raise Broken("the packed model ends early") from None
    need(len(out) == size, "the packed model's size")
    return bytes(out), at


def read_cwav(data):
    """The sound: rate, frames, and the samples of each channel."""
    need(data[:4] == b"CWAV" and len(data) >= 0x40, "the sound is no CWAV")
    order, head, _, size, blocks = struct.unpack_from("<HHIIH", data, 4)
    need((order, head, blocks) == (0xFEFF, 0x40, 2) and size == len(data), "sound: header")
    (info_kind, info, info_size), (data_kind, body, body_size) = struct.iter_unpack("<III", data[0x14:0x2C])
    need((info_kind, data_kind) == (0x7000, 0x7001), "sound: blocks")
    need(info == 0x40 and body == info + info_size and body + body_size == size and body % 32 == 0, "sound: block sizes")
    need(data[info:info + 4] == b"INFO" and data[body:body + 4] == b"DATA", "sound: block names")
    coding, loop, _, rate, _, frames, _, channels = struct.unpack_from("<BBHIIIII", data, info + 8)
    need(channels < 8 and info + 0x1C + 8 * channels <= body, "sound: channels")
    need(coding == 1 and not loop, "sound: 16-bit samples without a loop expected")
    need(channels == 2, f"sound: {channels} channels; the HOME Menu wants 2")
    need(rate in (32000, 44100), f"sound: {rate} Hz; 32000 and 44100 are known to play")
    need(0 < frames <= SECONDS * rate, f"sound: {frames / rate:.2f} s; {SECONDS} is the most")
    out, ends = [], [body + 8]
    for n in range(channels):
        kind, step = struct.unpack_from("<II", data, info + 0x20 + 8 * n)
        need(kind == 0x7100 and step < info_size, "sound: channels")
        kind, start = struct.unpack_from("<II", data, info + 0x1C + step)
        start += body + 8
        need(kind == 0x1F00 and start >= ends[-1] and start + 2 * frames <= size, "sound: samples outside the file")
        need(start % 32 == 0, f"sound: channel {n} starts {start % 32} bytes past a multiple of 32")
        ends.append(start + 2 * frames)
        out.append(struct.unpack_from("<%dh" % frames, data, start))
    return SimpleNamespace(rate=rate, frames=frames, channels=out)


def read_banner(data):
    """(the CGFX's bytes, the sound)"""
    need(data[:4] == b"CBMD" and len(data) > 0x88, "no banner (CBMD)")
    need(not any(data[4:8]) and not any(data[0x0C:0x84]), "banner: only one model for all languages expected")
    model, sound = struct.unpack_from("<I", data, 8)[0], struct.unpack_from("<I", data, 0x84)[0]
    need(model == 0x88 and sound % 16 == 0 and model < sound < len(data), "banner: offsets")
    packed = data[model:sound]
    cgfx, used = unpacked(packed)
    need(len(packed) - used < 16 and not any(packed[used:]), "banner: the model runs into the sound")
    return cgfx, read_cwav(data[sound:])
