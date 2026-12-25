"""Replay of the real game. Needs a ROM in rom/ and build/core (make -C port/core)."""
import hashlib
import json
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
const fs = require('fs'), [file, rom, session, inputs] = JSON.parse(fs.readFileSync(0));
require(file)({ log: () => {} }).then((m) => {
  const data = fs.readFileSync(rom), out = [];
  m.HEAPU8.set(data, 0x08000000);
  m._NodeBoot(data.length, 0, 0);
  if (session) m._KatamStartSession(3, 0, 5);
  const pad = m._malloc(8), n = m._KatamHashRegionCount(), sum = m._malloc(8 + 4 * n);
  inputs.forEach(([keys, cpu], f) => {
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
    def record(self, played, logged, online, said=None):
        """A log with the hashes of one run and the inputs of another."""
        rom = next((r for r in ROMS if "USA" in r.name), ROMS[0])
        head = "kind=game\nseed=5\nplayer_mask=3\nlocal_slot=0\nonline=%d\nrom_sha1=%s\n" % (
            online if said is None else said, hashlib.sha1(rom.read_bytes()).hexdigest())
        p = subprocess.run(["node", "-e", PLAY], capture_output=True, text=True, check=True,
                           input=json.dumps([str(util.ROOT / "build/core/katam-core.js"), str(rom), online, played]))
        data = util.FILE_HEADER + util.chunk(diag.CH_HEADER, head.encode())
        for f, low, high, *regions in json.loads(p.stdout.splitlines()[-1]):
            data += util.chunk(diag.CH_RECORDS, util.hash_record(f, high << 32 | low, regions))
        for f in range(0, len(logged), 60):
            data += util.chunk(diag.CH_RECORDS, util.input_records(logged[f:f + 60], f))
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


if __name__ == "__main__":
    unittest.main()
