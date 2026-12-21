#!/usr/bin/env python3
"""Audio check without ears: reads what the runtime sent to the sound device (USF_AUDIO_DUMP=dir: game.f32,
movie.f32, raw 48 kHz stereo float), writes them as 16-bit WAV files next to them, prints per-source numbers (length,
seconds with sound, peak, RMS, clipped samples, left/right balance) and draws one picture: the loudness envelope of
each source over time and its spectrogram (to see that it is music/voices and not noise or silence).

What it does not do: judge quality by itself; the numbers and the picture are for a person to read.

usage: .venv/bin/python -I tools/audio_report.py <dump dir> <out.jpg>
"""
import os
import sys
import wave

import numpy as np
from PIL import Image, ImageDraw

RATE = 48000


def load(path):
    a = np.fromfile(path, dtype=np.float32)
    return a[: len(a) // 2 * 2].reshape(-1, 2)


def to_wav(x, path):
    with wave.open(path, "wb") as w:
        w.setnchannels(2)
        w.setsampwidth(2)
        w.setframerate(RATE)
        w.writeframes((np.clip(x, -1, 1) * 32767).astype("<i2").tobytes())


def spectrogram(mono, width, height):
    n = 2048
    hops = max(1, (len(mono) - n) // width)
    cols = []
    win = np.hanning(n)
    for i in range(width):
        seg = mono[i * hops: i * hops + n]
        if len(seg) < n:
            seg = np.pad(seg, (0, n - len(seg)))
        mag = np.abs(np.fft.rfft(seg * win))[: n // 2]
        cols.append(20 * np.log10(mag + 1e-6))
    s = np.array(cols).T                                  # freq x time
    idx = (np.logspace(0, np.log10(n // 2 - 1), height)).astype(int)   # log frequency axis, low at the bottom
    s = s[idx][::-1]
    s = np.clip((s + 40) / 80, 0, 1)
    rgb = np.stack([s ** 0.7, s ** 1.5, (1 - s) * s * 2], axis=-1)
    return Image.fromarray((rgb * 255).astype(np.uint8))


def main():
    d, out = sys.argv[1], sys.argv[2]
    rows = []
    for name in ("game", "movie", "dsound"):
        p = os.path.join(d, name + ".f32")
        if not os.path.exists(p) or os.path.getsize(p) < RATE * 8:
            print("%-6s no data" % name)
            continue
        x = load(p)
        to_wav(x, os.path.join(d, name + ".wav"))
        secs = len(x) / RATE
        per = x[: int(secs) * RATE].reshape(int(secs), RATE, 2)
        rms_s = np.sqrt((per ** 2).mean(axis=(1, 2)))
        loud = (rms_s > 0.003).sum()
        bal = np.sqrt((x[:, 0] ** 2).mean()) / max(1e-9, np.sqrt((x[:, 1] ** 2).mean()))
        print("%-6s %6.1f s, sound in %d of %d s, peak %.3f, RMS %.4f, clipped %d samples, L/R %.2f" % (
            name, secs, loud, int(secs), np.abs(x).max(), np.sqrt((x ** 2).mean()), (np.abs(x) >= 0.999).sum(), bal))
        rows.append((name, x, secs))
    if not rows:
        return
    W, EH, SH = 1200, 120, 200
    img = Image.new("RGB", (W, len(rows) * (EH + SH + 30)), (18, 18, 22))
    dr = ImageDraw.Draw(img)
    for r, (name, x, secs) in enumerate(rows):
        y0 = r * (EH + SH + 30)
        mono = x.mean(axis=1)
        step = max(1, len(mono) // W)
        env = np.sqrt(np.add.reduceat(mono[: step * W] ** 2, np.arange(0, step * W, step)) / step)
        dr.text((6, y0 + 4), "%s: %.0f s (loudness envelope, then spectrogram, low frequencies at the bottom)" % (name, secs),
                fill=(255, 255, 0))
        for i, v in enumerate(env[:W]):
            h = int(min(1.0, v * 4) * (EH - 20))
            dr.line((i, y0 + EH, i, y0 + EH - h), fill=(90, 200, 255))
        img.paste(spectrogram(mono, W, SH), (0, y0 + EH + 10))
    img.save(out, "JPEG", quality=88)
    print("wrote", out)


if __name__ == "__main__":
    main()
