#!/usr/bin/env python3
"""gen_fixtures.py <dir> — small deterministic inputs for test-max.sh."""
import os
import random
import struct
import sys

td = sys.argv[1]


def put(name, data):
    with open(os.path.join(td, name), "wb") as f:
        f.write(data)


def f64(values):
    return struct.pack("<%dd" % len(values), *values)


rng = random.Random(11)
words = [bytes(rng.choice(b"etaoinshrdlucmfw") for _ in range(rng.randint(2, 9))) for _ in range(900)]
put("text.txt", b" ".join(rng.choice(words) for _ in range(14000)))
put("records.bin", b"".join(struct.pack("<IHHf", i, i * 7 % 65536, rng.randint(0, 9), i / 3) for i in range(6000)))
put("random.bin", rng.randbytes(70000))
put("zeros.bin", bytes(200000))

v, walk = 230.0, []
for _ in range(12000):
    v += rng.gauss(0, 0.05)
    walk.append(round(v, 2))
put("walk.f64", f64(walk))
t, rows = 1_700_000_000_000_000, []
for i in range(4000):
    t += 1_000_000
    rows += [float(t), walk[i], round(walk[i] / 7, 1), float(i // 500)]
put("rows.f64", f64(rows))
put("gaps.f64", f64([float("nan") if rng.random() < 0.05 else x for x in walk]))
put("special.f64", f64([float("nan"), float("inf"), -0.0, 0.0, 5e-324, 1.7e308, -1.0] * 700))
# decimals around zero: some of them round to -0.0, which == takes for 0.0
zero = random.Random(5)
put("negzero.f64", f64([round(zero.gauss(0, 0.05), 2) for _ in range(6000)]))
# integers at the edge of what a double holds, so differences are as large as
# they get
put("huge.f64", f64([float(rng.choice((-1, 1)) * rng.randint(2**60, 2**62)) for _ in range(3000)]))
# microsecond timestamps with outages of eight hours, then larger jumps still:
# a step this long once cost the whole archive
ts, big = 1_700_000_000_000_000, []
for i in range(3000):
    ts += 1_000_000 if i % 700 else 8 * 3600 * 1_000_000
    big.append(float(ts))
put("outage.f64", f64(big))
v, jumps = 0, []
for _ in range(3000):
    v += rng.choice((-1, 1)) * rng.randint(2**30, 2**50)
    jumps.append(float(v))
put("jumps.f64", f64(jumps))
put("full.f64", f64([rng.random() for _ in range(6000)]))
put("tail5.f64", f64(walk[:900]) + b"abcde")

# 4:2:0 frames: a drifting gradient with a moving square and a little noise,
# at a size that is not a multiple of anything
W, H, frames = 70, 45, bytearray()
CW, CH = (W + 1) // 2, (H + 1) // 2
for n in range(13):
    for y in range(H):
        for x in range(W):
            sq = 60 if 5 + 2 * n <= x < 25 + 2 * n and 10 <= y < 30 else 0
            frames.append((x + 2 * y + 3 * n + sq + rng.randint(0, 2)) & 255)
    for c in range(2):
        for y in range(CH):
            for x in range(CW):
                frames.append((100 + 20 * c + x + n) & 255)
put("clip-70x45.yuv", bytes(frames))
fb = W * H + 2 * CW * CH
y4m = b"YUV4MPEG2 W70 H45 F25:1 Ip A1:1 C420jpeg\n"
for n in range(13):
    y4m += b"FRAME\n" + bytes(frames[n * fb:(n + 1) * fb])
put("clip.y4m", y4m)
