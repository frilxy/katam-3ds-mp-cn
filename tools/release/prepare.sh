# prepare.sh : makes what the runs put on the card of the emulated console: saves (none is from a real game) and two wrong ROMs. Into tmp/release
cd "$(dirname "$0")/../.." || exit 1; . port/env.sh; T=tmp/release; mkdir -p $T/saves
[ -s rom/katam.gba ] || { echo "rom/katam.gba is missing"; exit 1; }
make -s -C port/core save && node port/core/tests/save_images.js $T/saves || exit 1
python3 - <<'PY' || exit 1
rom = bytearray(open("rom/katam.gba", "rb").read())
for name, at in ("other", 0x2D7850), ("damaged", 0xFFFFFF):  # one wrong byte each, damaged: the very last
    rom[at] ^= 1
    open("tmp/release/saves/%s.gba" % name, "wb").write(rom)
    rom[at] ^= 1
PY
echo 0 > $T/s0.txt; echo "picture=wide" > $T/wide_only.txt
