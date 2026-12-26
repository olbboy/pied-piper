#!/usr/bin/env python3
"""gen_ts.py <dir> [small] — columns of doubles as sensors leave them: counts of
something, multiplied, shifted, rounded, with holes. Deterministic."""
import os
import random
import struct
import sys

out, small = sys.argv[1], len(sys.argv) > 2
N = 1500 if small else 70000                    # a little over one block
r = random.Random(11)
NAN = float("nan")


def put(name, v):
    with open(os.path.join(out, name + ".f64"), "wb") as f:
        f.write(struct.pack("<%dd" % len(v), *v))


def f32(x):
    return struct.unpack("<f", struct.pack("<f", x))[0]


def walk(n=N, step=12, start=3000):
    v, a = [], start
    for _ in range(n):
        a += round(r.gauss(0, step) - (a - start) / 200)
        v.append(a)
    return v


w = walk()
put("decimals", [x / 100 for x in w])
put("step-600", [x / 600 for x in w])                       # an average over ten minutes
put("step-ratio", [x * 1650 / 4095 for x in w])             # an ADC's own unit
put("step-rounded", [round(x * 0.327927 - 0.273216, 6) for x in w])
put("step-shifted", [(x * 10 + 5) / 1e6 for x in w])
put("step-lost", [x * 0.40293040293040294 * 1.0000001 for x in w])
put("float32", [f32(x / 10) for x in w])
put("float32-raw", [f32(x * 0.7312345) for x in w])
put("few-levels", [x / 1e6 for x in __import__("itertools").accumulate(
    r.choice((0, 92870, -92870, 96650, -96650, 2350, -4430, 187440, -187441)) for _ in range(N))])
put("rows-of-3", [y for i, x in enumerate(w[:N // 3]) for y in (i * 0.1, x / 8, 1e6 + i // 50)])
put("holes", [NAN if r.random() < 0.3 else x / 100 for x in w])
put("mostly-holes", [x / 7 if i % 6 == 0 else NAN for i, x in enumerate(w)])
put("rows-with-holes", [NAN if r.random() < 0.2 else y for i, x in enumerate(w[:N // 2]) for y in (x / 100, i * 5)])
put("bad-values", [r.choice((NAN, -0.0, float("inf"), -float("inf"), 5e-324, 1.7e308, -1.7e308))
                   if r.random() < 0.02 else x / 100 for x in w])
nans = [struct.unpack("<d", struct.pack("<Q", b))[0] for b in
        (0x7FF8000000000000, 0xFFF8000000000000, 0x7FF0000000000001, 0x7FFFFFFFFFFFFFFF)]
put("kinds-of-nan", [r.choice(nans) for _ in w])
put("clock", [1.6e9 + i * 60 for i in range(N)])
put("clock-uneven", [1.6e9 + int(i * 1.0476) for i in range(N)])
put("clock-micros", [1.6e15 + i * 20000 + (3.6e9 * 6 if i > N // 2 else 0) for i in range(N)])
put("noise", [struct.unpack("<d", struct.pack("<Q", r.getrandbits(64)))[0] for _ in range(N)])
put("computed", [x / 100 * 1.8 + 32 for x in w])
put("ends", [r.choice((1.7976931348623157e308, -1.7976931348623157e308, 2.2e-308, 0.0)) for _ in w])
put("large", [x * 1e18 for x in w])
put("whole-large", [float(9007199254740993 + 2 * x * 7) for x in w])
put("tiny", [x * 1e-300 for x in w])
put("changes", w[:N // 3] + [x / 600 for x in w[:N // 3]] + [f32(x / 7) for x in w[:N // 3]])
for k, v in (("empty", NAN), ("zero", 0.0), ("minus-zero", -0.0), ("same", 21.37), ("same-odd", 0.1 + 0.2), ("same-inf", float("inf"))):
    put("one-" + k, [v] * (N * 3 if not small else N))
for n in (1, 2, 3, 5, 9, 17, 50):
    put("short-%02d" % n, [x / 100 for x in w[:n]])
    put("short-odd-%02d" % n, [NAN if i % 3 == 1 else x / 7 for i, x in enumerate(w[:n])])

# Tables: rows of columns that have nothing to do with each other, one after the
# other, and each of those columns again by itself.
def table(name, cols, by_itself=False, cut=0):
    v = [x for row in zip(*cols) for x in row]
    put(name, v[:len(v) - cut])
    if by_itself:
        for i, c in enumerate(cols):
            put("%s.%d" % (name, i), c)


m = 400 if small else 20000
seven = [[1.7e9 + 60 * i for i in range(m)],
         [x / 100 for x in walk(m, 30, 23000)],
         [x / 600 for x in walk(m, 9, 8000)],
         [NAN if r.random() < 0.2 else x / 1000 for x in walk(m, 5, 400)],
         [50.0] * m,
         [f32(x * 0.1) for x in walk(m, 50, 0)],
         [float(i // 50 % 2) for i in range(m)]]
table("table-7", seven, by_itself=True)
table("table-7-cut", seven, cut=4)
table("table-300", [[(k * 1000 + x) / (10.0 ** (k % 4)) for x in walk(m // 40, 3 + k % 9, 50 * k)] for k in range(300)])
