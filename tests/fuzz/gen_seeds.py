#!/usr/bin/env python3
"""gen_seeds.py <pp> <fixtures> <out> — starting points for the three fuzzers,
made from the small inputs of tests/gen_fixtures.py."""
import os
import random
import struct
import subprocess
import sys

pp, fx, out = sys.argv[1:]
for d in ("block", "archive", "roundtrip"):
    os.makedirs(os.path.join(out, d), exist_ok=True)


def put(kind, name, data):
    with open(os.path.join(out, kind, name), "wb") as f:
        f.write(data)


W, H = 20, 16                                   # small frames cut from the fixture
clip = open(fx + "/clip-70x45.yuv", "rb").read()
fb0, small = 70 * 45 + 2 * 35 * 23, b""
for k in range(3):
    f = clip[k * fb0:(k + 1) * fb0]
    small += b"".join(f[y * 70:y * 70 + W] for y in range(H))
    for p in range(2):
        c = f[70 * 45 + p * 35 * 23:]
        small += b"".join(c[y * 35:y * 35 + W // 2] for y in range(H // 2))

cases = []
for name, size, plain, best in (("text.txt", 3000, 1, 4), ("records.bin", 3000, 1, 4),
                                ("random.bin", 400, 1, 4), ("walk.f64", 4000, 0, 3),
                                ("rows.f64", 4000, 0, 3), ("gaps.f64", 4000, 0, 3),
                                ("special.f64", 800, 0, 3), ("negzero.f64", 2400, 0, 3),
                                ("jumps.f64", 2400, 0, 3),
                                ("full.f64", 1600, 0, 3)):
    cases.append((name, open(os.path.join(fx, name), "rb").read()[:size], plain, best))
cases.append(("clip", small, 2, 5))
# texture on the move, large enough for motion vectors in both directions
tex = random.Random(8).randbytes(80 * 40)
pan = b"".join(tex[y * 80 + abs(t - (y < 16)) * 7:][:w] for t in (0, 1)
               for w, h in ((40, 40), (20, 20), (20, 20)) for y in range(h))
cases.append(("pan", pan, 2, 5))
for n in ("tidy", "ragged", "quotes", "odd-numbers", "odd-times", "products", "us-dates", "iso-fraction"):
    p = os.path.join(fx, n + ".csv")
    if os.path.exists(p):
        cases.append((n, open(p, "rb").read()[:1000], None, 4))
for n in ("step-600", "step-rounded", "few-levels", "float32", "holes", "rows-of-3", "rows-with-holes", "bad-values",
          "one-same", "clock-uneven", "changes",
          "table-7", "table-300", "related-few", "related-loud"):
    cases.append((n, open(os.path.join(fx, n + ".f64"), "rb").read()[:{"table-300": 9600, "related-few": 4800, "related-loud": 4800}.get(n, 4000)], 0,
                  {"table-7": 3, "related-few": 3}.get(n)))
for n in sorted(os.listdir(fx)):
    if n.endswith(".mp3"):
        cases.append((n, open(os.path.join(fx, n), "rb").read()[:2000], None, 6))
    if n.endswith((".jpg", ".zip", ".gz", ".png")) and os.path.getsize(os.path.join(fx, n)) < 60000:
        cases.append((n, open(os.path.join(fx, n), "rb").read(), None, 4))

tmp = os.path.join(out, "tmp")
for name, data, plain, best in cases:
    for sel in (plain, best):
        if sel is None:
            continue
        w, h = (40, 40) if name == "pan" else (W, H)
        if sel in (3, 4) and plain is not None:
            data = data[:800]                   # slow under instrumentation
        put("roundtrip", "%s-%d" % (name, sel), bytes([sel + 126 if sel in (2, 5) else sel, w - 1, h - 1]) + data)
        open(tmp, "wb").write(data)
        flags = {0: ["-k", "ts"], 1: ["-k", "lz"], 2: ["-g", "%dx%d" % (w, h)], 3: ["-x", "-k", "ts"],
                 4: ["-x", "-k", "lz"], 5: ["-x", "-g", "%dx%d" % (w, h)], 6: ["-k", "mp3"]}[sel]
        subprocess.run([pp, "c", "-q", *flags, tmp, tmp + ".pp"], check=True)
        arc = open(tmp + ".pp", "rb").read()
        put("archive", "%s-%d" % (name, sel), arc)
        meta, = struct.unpack("<I", arc[32:36])
        size, = struct.unpack("<I", arc[36 + meta:40 + meta])
        head = bytes([sel, len(data) & 255, len(data) >> 8, w - 1, h - 1, 1])
        put("block", "%s-%d" % (name, sel), head + arc[40 + meta:40 + meta + size])


def num(b, i):
    v = s = 0
    while True:
        v, s, i = v | (b[i] & 127) << s, s + 7, i + 1
        if b[i - 1] < 128:
            return v, i


def put_num(v):
    return bytes([v & 127 | 128]) + put_num(v >> 7) if v > 127 else bytes([v])


# Columns in parts (method 11): -x writes them for more numbers than a fuzzer
# gets, so these are made by hand, of one part, and have to be right.
for name, size in (("holes", 800), ("table-7", 960), ("related-few", 4800), ("related-loud", 4640)):
    data = open(os.path.join(fx, name + ".f64"), "rb").read()[:size]
    open(tmp, "wb").write(data)
    got = []
    for flags in ([], ["-x"]):
        subprocess.run([pp, "c", "-q", *flags, "-k", "ts", tmp, tmp + ".pp"], check=True)
        got.append(open(tmp + ".pp", "rb").read())
    meta, = struct.unpack("<I", got[1][32:36])
    p = got[0][40 + struct.unpack("<I", got[0][32:36])[0]:]
    if p[0] == 4:
        n, i = num(p, 1)
        lens, cols = [], []
        for _ in range(n):
            v, i = num(p, i)
            lens.append(v)
        for v in lens:
            cols.append(b"\x0b" + put_num(v) + p[i:i + v])
            i += v
        p = b"\x09" + put_num(n) + b"".join(put_num(len(c)) for c in cols) + b"".join(cols)
    else:
        p = b"\x0b" + put_num(len(p)) + p
    arc = got[1][:36 + meta] + struct.pack("<I", len(p)) + p
    open(tmp + ".pp", "wb").write(arc)
    subprocess.run([pp, "d", "-q", tmp + ".pp", tmp + ".out"], check=True)
    assert open(tmp + ".out", "rb").read() == data, name
    put("archive", name + "-parts", arc)
    if size < 1024:
        put("block", name + "-parts", bytes([3, size & 255, size >> 8, 0, 0, 1]) + p)
os.remove(tmp + ".out")
os.remove(tmp)
os.remove(tmp + ".pp")
