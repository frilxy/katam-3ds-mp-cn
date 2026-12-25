"""Make the sound the HOME Menu plays with the banner: 32 kHz, stereo, 16 bits, at most 3 s."""
import array
import subprocess
import sys
import wave

RATE = 32000
LONGEST = 2.9  # seconds
LOUDEST = 0.7  # of full scale, about -3 dB; quieter songs are left as they are
FADE_IN, FADE_OUT = 0.002, 0.02  # seconds, against clicks
BLOCK = 800  # frames; whole blocks put both channels on a multiple of 32 bytes in the banner


def make(source, target, ffmpeg):
    done = subprocess.run([ffmpeg, "-v", "error", "-i", str(source), "-t", str(LONGEST), "-ac", "2", "-ar", str(RATE),
                           "-f", "f32le", "-"], stdout=subprocess.PIPE)
    if done.returncode:
        raise SystemExit(f"{source}: cannot be read")
    song = array.array("f")
    song.frombytes(done.stdout)
    if sys.byteorder == "big":
        song.byteswap()
    frames = len(song) // 2
    peak = max(map(abs, song), default=0)
    if not peak:
        raise SystemExit(f"{source}: silent or empty")
    gain = min(1, LOUDEST / peak)
    out = array.array("h")
    for n in range(frames):
        fade = min(1, n / (FADE_IN * RATE), (frames - 1 - n) / (FADE_OUT * RATE))
        out.extend(round(v * gain * fade * 32767) for v in song[2 * n:2 * n + 2])
    out.extend([0] * (2 * (-frames % BLOCK)))
    if sys.byteorder == "big":
        out.byteswap()
    with wave.open(str(target), "wb") as wav:
        wav.setnchannels(2)
        wav.setsampwidth(2)
        wav.setframerate(RATE)
        wav.writeframes(out.tobytes())
