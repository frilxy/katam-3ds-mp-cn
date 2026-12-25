"""Plain generated icon, banner and near-silent banner sound. Usage: make_art.py OUTDIR"""
import os, struct, sys, wave, zlib

def png(path, w, h, pixel):
    raw = b"".join(b"\0" + b"".join(bytes(pixel(x, y)) for x in range(w)) for y in range(h))
    chunk = lambda t, d: struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d))
    with open(path, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 6, 0, 0, 0))
                + chunk(b"IDAT", zlib.compress(raw)) + chunk(b"IEND", b""))

def blocks(w, h, cell):
    """A memory-map motif: coloured cells on a dark ground."""
    colours = [(86, 180, 233), (230, 159, 0), (0, 158, 115), (240, 228, 66)]
    def pixel(x, y):
        cx, cy = x // cell, y // cell
        if x % cell < 2 or y % cell < 2 or (cx * 7 + cy * 3) % 5 > 2:
            return (24, 28, 44, 255)
        return colours[(cx + cy * 2) % 4] + (255,)
    return pixel

out = sys.argv[1]
os.makedirs(out, exist_ok=True)
png(f"{out}/icon.png", 48, 48, blocks(48, 48, 12))
png(f"{out}/banner.png", 256, 128, blocks(256, 128, 32))
with wave.open(f"{out}/banner.wav", "wb") as w:
    w.setnchannels(2); w.setsampwidth(2); w.setframerate(22050)
    w.writeframes(b"\0" * 4 * 11025)
