#!/usr/bin/env python3
"""Original procedural launcher icon (midnight ctOS steel + glowing cyan hexagonal grid & signal crest)
for Watch_Dogs Android across all mipmap densities. Pure Python (zero external assets).
usage: make_icon.py <res dir>"""
import math, os, struct, sys, zlib

def write_png(path, w, h, rgba):
    def chunk(tag, data):
        return struct.pack('>I', len(data)) + tag + data + struct.pack('>I', zlib.crc32(tag + data) & 0xFFFFFFFF)
    raw = bytearray()
    row = w * 4
    for y in range(h):
        raw.append(0)
        raw.extend(rgba[y * row:(y + 1) * row])
    png = b'\x89PNG\r\n\x1a\n'
    png += chunk(b'IHDR', struct.pack('>IIBBBBB', w, h, 8, 6, 0, 0, 0))
    png += chunk(b'IDAT', zlib.compress(bytes(raw), 9))
    png += chunk(b'IEND', b'')
    os.makedirs(os.path.dirname(path) or '.', exist_ok=True)
    with open(path, 'wb') as f:
        f.write(png)

def seg_dist(px, py, x1, y1, x2, y2):
    vx, vy = x2 - x1, y2 - y1
    wx, wy = px - x1, py - y1
    l2 = vx * vx + vy * vy
    t = 0.0 if l2 == 0 else max(0.0, min(1.0, (wx * vx + wy * vy) / l2))
    return math.hypot(px - (x1 + t * vx), py - (y1 + t * vy))

def render(size):
    out = bytearray(size * size * 4)
    s = size / 512.0
    # Stylized geometric "W" + ctOS outer hexagonal ring + circuit nodes (original procedural vector art)
    w_segs = [
        (140.0, 178.0, 188.0, 336.0),
        (188.0, 336.0, 256.0, 214.0),
        (256.0, 214.0, 324.0, 336.0),
        (324.0, 336.0, 372.0, 178.0),
    ]
    nodes = [(140.0, 178.0), (188.0, 336.0), (256.0, 214.0), (324.0, 336.0), (372.0, 178.0)]
    for y in range(size):
        for x in range(size):
            px, py = (x + 0.5) / s, (y + 0.5) / s
            bx = max(16 + 108 - px, px - (496 - 108), 0.0)
            by = max(16 + 108 - py, py - (496 - 108), 0.0)
            if bx * bx + by * by > 108 * 108:
                continue

            dx, dy = px - 256.0, py - 256.0
            dist = math.hypot(dx, dy)
            t = max(0.0, min(1.0, py / 512.0))
            glow = max(0.0, 1.0 - dist / 280.0) ** 1.6
            r = int(10 + 8 * t + 6 * glow)
            g = int(15 + 12 * t + 46 * glow)
            b = int(22 + 16 * t + 68 * glow)
            a = 255

            # Subtle ctOS horizontal scanlines + grid
            if (int(py) % 14) == 0:
                r = min(255, r + 6)
                g = min(255, g + 14)
                b = min(255, b + 18)

            # Hexagonal ctOS outer frame
            ax, ay = abs(dx), abs(dy)
            hex_r = max(ax * 0.8660254 + ay * 0.5, ay)
            if 170.0 <= hex_r <= 186.0:
                # Cyan frame with glitch gap on right
                if not (abs(dy) < 18.0 and dx > 120.0):
                    r, g, b = 0, 206, 238
            elif 154.0 <= hex_r <= 159.0:
                r, g, b = 38, 84, 104

            # Glowing geometric signal "W" strokes
            md = min(seg_dist(px, py, *seg) for seg in w_segs)
            if md < 16.0:
                core = max(0.0, 1.0 - md / 16.0)
                r = int(r + (235 - r) * core)
                g = int(g + (252 - g) * core)
                b = int(b + (255 - b) * core)
            elif md < 34.0:
                halo = (1.0 - (md - 16.0) / 18.0) ** 2
                r = min(255, int(r + 12 * halo))
                g = min(255, int(g + 165 * halo))
                b = min(255, int(b + 205 * halo))

            # Glowing node dots at vertices
            for nx, ny in nodes:
                nd = math.hypot(px - nx, py - ny)
                if nd < 13.0:
                    r, g, b = 0, 232, 255
                elif nd < 19.0:
                    r, g, b = 12, 34, 48

            idx = (y * size + x) * 4
            out[idx:idx + 4] = bytes((min(255, r), min(255, g), min(255, b), a))
    return out

def main():
    res = sys.argv[1]
    sizes = {'mdpi': 48, 'hdpi': 72, 'xhdpi': 96, 'xxhdpi': 144, 'xxxhdpi': 192}
    for k, sz in sizes.items():
        write_png(f'{res}/mipmap-{k}/ic_launcher.png', sz, sz, render(sz))
    write_png('docs/icon_512.png', 512, 512, render(512))

if __name__ == '__main__':
    main()
