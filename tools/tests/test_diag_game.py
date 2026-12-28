"""Replay of the real game. Needs a ROM in rom/ and build/core (make -C port/core)."""
import hashlib
import json
import os
import pathlib
import subprocess
import sys
import unittest

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import util  # noqa: E402
from util import diag  # noqa: E402

ROMS = sorted((util.ROOT / "rom").glob("*.gba")) if (util.ROOT / "rom").is_dir() else []
FRAMES, BROKEN = 900, 500
# Plays without the replay code, so that both cannot be wrong in the same way.
PLAY = """
const fs = require('fs'), [file, rom, session, inputs, wide, menu, colours] = JSON.parse(fs.readFileSync(0));
require(file)({ log: () => {} }).then((m) => {
  const data = fs.readFileSync(rom), out = [];
  m.HEAPU8.set(data, 0x08000000);
  m._NodeBoot(data.length, 0, 0);
  const colour = m._malloc(4);
  m.HEAPU8.set(colours, colour);
  if (session) m._KatamStartSession(3, 0, 5, colour);
  if (menu) m._KatamStartMenu();
  const pad = m._malloc(8), n = m._KatamHashRegionCount(), sum = m._malloc(8 + 4 * n);
  inputs.forEach(([keys, cpu], f) => {
    if (wide && f in wide) m.HEAPU8[m._gPortWideView] = wide[f];
    if (f % 60 === 0) { m._NodeHash(sum); out.push([f, ...m.HEAPU32.subarray(sum >> 2, (sum >> 2) + 2 + n)]); }
    m.HEAPU16.set(keys, pad >> 1);
    m._KatamFrame(pad, cpu, 1);
  });
  console.log(JSON.stringify(out));
});
"""


def keys(f, slot):
    x = (f // (9 + slot)) * 2654435761 + slot * 40503 & 0xFFFFFFFF
    return (0x10, 0x11, 0x20, 0x02, 0x41, 0x12)[(x >> 16) % 6]


@unittest.skipUnless(ROMS and (util.ROOT / "build/core/katam-core.js").is_file(), "no ROM or no build of the game")
class Game(unittest.TestCase):
    def record(self, played, logged, online, said=None, core="core", wide=None, notes=(), more="", menu=False, colours=(255,) * 4):
        """A log with the hashes of one run and the inputs of another. wide: frame -> picture, notes: what of it the log says."""
        rom = next((r for r in ROMS if "USA" in r.name), ROMS[0])
        head = "kind=game\nseed=5\nplayer_mask=3\nlocal_slot=0\nonline=%d\nrom_sha1=%s\n" % (
            online if said is None else said, hashlib.sha1(rom.read_bytes()).hexdigest()) + more
        p = subprocess.run(["node", "-e", PLAY], capture_output=True, text=True, check=True,
                           input=json.dumps([str(pathlib.Path(os.environ.get("KATAM_CORE") or util.ROOT / "build" / core) / "katam-core.js"),
                                             str(rom), online, played, wide, menu, colours]))
        data = util.FILE_HEADER + util.chunk(diag.CH_HEADER, head.encode())
        for f, low, high, *regions in json.loads(p.stdout.splitlines()[-1]):
            data += util.chunk(diag.CH_RECORDS, util.hash_record(f, high << 32 | low, regions))
        for f in range(0, len(logged), 60):
            data += util.chunk(diag.CH_RECORDS, util.input_records(logged[f:f + 60], f))
        for f, on in notes:
            data += util.chunk(diag.CH_RECORDS, util.note_record(f, on, diag.PICTURE_NOTE))
        return diag.Log(data)

    def test_online(self):
        inputs = [((keys(f, 0), keys(f, 1), 0, 0), 12) for f in range(FRAMES)]
        out = util.folder()
        r = diag.replay(self.record(inputs, inputs, 1), outdir=out)
        self.assertEqual((r.checked, r.mismatch, r.frame), (15, None, FRAMES))
        picture = (out / "picture.ppm").read_bytes()
        self.assertEqual(len(picture), 15 + 240 * 160 * 3)
        self.assertGreater(len(set(picture[15 + 3 * i:18 + 3 * i] for i in range(240 * 160))), 16)

        wrong = list(inputs)
        for f in range(BROKEN, BROKEN + 20):
            wrong[f] = ((inputs[f][0][0] ^ 0x31, *inputs[f][0][1:]), 12)
        r = diag.replay(self.record(inputs, wrong, 1))
        self.assertEqual((r.mismatch, r.last_good), (540, 480))
        self.assertTrue(r.regions)

    def test_single_player(self):
        """Such a game starts at the title, without KatamStartSession."""
        inputs = [((8 if f % 90 < 5 else keys(f, 0), 0, 0, 0), 14) for f in range(FRAMES)]
        r = diag.replay(self.record(inputs, inputs, 0))
        self.assertEqual((r.checked, r.mismatch, r.frame), (15, None, FRAMES))
        self.assertEqual(diag.replay(self.record(inputs, inputs, 0, said=1)).mismatch, 0)

    def test_colours(self):
        """The colours of the Kirbys are part of the state, so the log has to say them. A log without them is from before they could be chosen."""
        inputs = [((keys(f, 0), keys(f, 1), 0, 0), 12) for f in range(FRAMES)]
        said = "colours=13,2,255,20\n"
        r = diag.replay(self.record(inputs, inputs, 1, colours=(13, 2, 255, 20), more=said))
        self.assertEqual((r.checked, r.mismatch, r.frame), (15, None, FRAMES))
        self.assertEqual(diag.replay(self.record(inputs, inputs, 1, colours=(13, 2, 255, 20))).mismatch, 0)
        self.assertEqual(diag.replay(self.record(inputs, inputs, 1, more=said)).mismatch, 0)
        for wrong in ("13,2,255", "13,2,255,24", "a,b,c,d", ""):
            self.assertEqual(diag.colours(diag.Log(util.FILE_HEADER + util.chunk(diag.CH_HEADER, b"colours=%s\n" % wrong.encode()))), [255] * 4)

    def test_one_file(self):
        """Single play of a save in the list begins on the page with START GAME, and the log says so."""
        inputs = [((1 if f % 40 in (20, 21, 22) else 0, 0, 0, 0), 14) for f in range(FRAMES)]
        r = diag.replay(self.record(inputs, inputs, 0, menu=True, more="one_file=1\nversion=9\n"))
        self.assertEqual((r.checked, r.mismatch, r.frame), (15, None, FRAMES))
        self.assertEqual(diag.replay(self.record(inputs, inputs, 0, menu=True, more="version=9\n")).mismatch, 0)

    @unittest.skipUnless((util.ROOT / "build/game3ds/host/katam-core.js").is_file(), "no build with the switch: make -C port/ctr soundhost")
    def test_picture_changed_while_playing(self):
        """The rooms entered after it go by the new picture, so the replay has to change it on the same frame."""
        n = 3000
        inputs = [((8 if f % 40 < 3 else 1 if f % 40 in (20, 21, 22) else 0, 0, 0, 0), 14) for f in range(n)]
        for start, wide in (("classic", {100: 1}), ("wide", {0: 1, 100: 0}), ("wide", {0: 1, 100: 0, 200: 1, 201: 0})):
            how = dict(core="game3ds/host", wide=wide, more="picture=%s\nversion=192\n" % start)
            notes = [x for x in wide.items() if x[0]]
            r = diag.replay(self.record(inputs, inputs, 0, notes=notes, **how))
            self.assertEqual((r.checked, r.mismatch, r.frame), (n // 60, None, n))
            self.assertIsNotNone(diag.replay(self.record(inputs, inputs, 0, **how)).mismatch, "the change makes no difference here")


if __name__ == "__main__":
    unittest.main()
