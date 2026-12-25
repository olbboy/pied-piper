#!/usr/bin/env python3
"""gen_packed.py <dir> [small] — JPEG, zip, gzip and PNG files, whole and damaged;
with `small`, a few hundred bytes each, for fuzzers.

Standard library only, so the JPEGs come from a little encoder below. It is not
libjpeg, which is the point: it can be told to do what libjpeg never does."""
import gzip
import heapq
import io
import math
import os
import random
import struct
import sys
import zipfile
import zlib

td = sys.argv[1]
SMALL = len(sys.argv) > 2
rng = random.Random(21)


def put(name, data):
    with open(os.path.join(td, name), "wb") as f:
        f.write(data)


# ---------------- JPEG ----------------

ZZ = sorted(range(64), key=lambda i: (i // 8 + i % 8, i % 8 if (i // 8 + i % 8) % 2 == 0 else i // 8))
COS = [[math.cos((2 * x + 1) * u * math.pi / 16) * (math.sqrt(.125) if u == 0 else .5) for x in range(8)] for u in range(8)]


def picture(w, h, c):
    def at(x, y):
        v = 90 + 60 * math.sin(x / 9 + c) + 30 * math.cos(y / 7) + (45 if (x // 13 + y // 11) % 3 == 0 else 0)
        return v + ((x * 7919 + y * 104729 + c) % 13)
    return [[at(min(x, w - 1), min(y, h - 1)) - 128 for x in range((w + 47) // 8 * 8)] for y in range((h + 47) // 8 * 8)]


def blocks(pix, bw, bh, q):
    out = []
    for by in range(bh):
        for bx in range(bw):
            rows = [[sum(pix[by * 8 + y][bx * 8 + x] * COS[u][x] for x in range(8)) for u in range(8)] for y in range(8)]
            f = [sum(rows[y][u] * COS[v][y] for y in range(8)) for v in range(8) for u in range(8)]
            out.append([round(f[ZZ[k]] / q[k]) for k in range(64)])
    return out


def code_lengths(freq):
    freq = dict(freq)
    freq[256] = 0                                    # reserves the code of all ones
    while True:
        heap = [(n, s, (s,)) for s, n in freq.items()]
        heapq.heapify(heap)
        depth = dict.fromkeys(freq, 0)
        while len(heap) > 1:
            a, b = heapq.heappop(heap), heapq.heappop(heap)
            for s in a[2] + b[2]:
                depth[s] += 1
            heapq.heappush(heap, (a[0] + b[0], min(a[1], b[1]), a[2] + b[2]))
        if max(depth.values()) <= 16:
            break
        freq = {s: (n + 1) // 2 for s, n in freq.items()}
    last = max(depth.values())                       # the reserved one goes to the very end
    order = sorted((s for s in depth if s != 256), key=lambda s: (depth[s], s))
    lens = sorted(depth.values())[:-1] if len(order) else []
    counts = [0] * 17
    for n in lens:
        counts[max(n, 1)] += 1
    assert last <= 16
    return counts[1:], order


def codes(counts, order):
    c, k, out = 0, 0, {}
    for n in range(1, 17):
        for _ in range(counts[n - 1]):
            out[order[k]] = (c, n)
            c += 1
            k += 1
        c <<= 1
    return out


def scan_ops(comps, mx, my, w, h, hm, vm, scan, prog, ri, maxrun):
    """The scan as a list of (table, symbol), (None, value, bits) and 'R'."""
    cs, ss, se, ah, al = scan
    ops, pred, run, tail = [], dict.fromkeys(cs, 0), 0, []

    def mag(v):
        n = abs(v).bit_length()
        return n, (v if v >= 0 else v + (1 << n) - 1)

    def flush():
        nonlocal run, tail
        if run:
            n = run.bit_length() - 1
            ops.append(("a%d" % (cs[0] > 0), n << 4))
            if n:
                ops.append((None, run - (1 << n), n))
            ops.extend((None, b, 1) for b in tail)
        run, tail = 0, []

    def block(c, b):
        nonlocal run, tail
        k0, t = ss, "a%d" % (c > 0)
        if ss == 0:
            if ah:
                ops.append((None, b[0] >> al & 1, 1))
            else:
                v = b[0] >> al
                n, e = mag(v - pred[c])
                pred[c] = v
                ops.append(("d%d" % (c > 0), n))
                if n:
                    ops.append((None, e, n))
            k0 = 1
        if se == 0:
            return
        zeros = 0
        if not ah:
            for k in range(k0, se + 1):
                v = int(math.copysign(abs(b[k]) >> al, b[k]))
                if not v:
                    zeros += 1
                    continue
                flush()
                while zeros > 15:
                    ops.append((t, 0xF0))
                    zeros -= 16
                n, e = mag(v)
                ops.append((t, zeros << 4 | n))
                ops.append((None, e, n))
                zeros = 0
            if zeros:
                if prog:
                    run += 1
                    if run == maxrun:
                        flush()
                else:
                    ops.append((t, 0))
            return
        a = [abs(b[k]) >> al for k in range(64)]
        eob = max([k for k in range(k0, se + 1) if a[k] == 1], default=0)
        fix = []
        for k in range(k0, se + 1):
            if not a[k]:
                zeros += 1
                continue
            while zeros > 15 and k <= eob:
                flush()
                ops.append((t, 0xF0))
                ops.extend((None, x, 1) for x in fix)
                fix = []
                zeros -= 16
            if a[k] > 1:
                fix.append(a[k] & 1)
                continue
            flush()
            ops.append((t, zeros << 4 | 1))
            ops.append((None, int(b[k] >= 0), 1))
            ops.extend((None, x, 1) for x in fix)
            fix, zeros = [], 0
        if zeros or fix:
            run += 1
            tail += fix
            if run == maxrun or len(tail) > 900:
                flush()

    if len(cs) > 1:
        units = [(x, y) for y in range(my) for x in range(mx)]
    else:
        c = comps[cs[0]]
        nw, nh = (-(-w * c["h"] // hm) + 7) // 8, (-(-h * c["v"] // vm) + 7) // 8
        units = [(x, y) for y in range(nh) for x in range(nw)]
    for i, (x, y) in enumerate(units):
        if ri and i and i % ri == 0:
            flush()
            ops.append("R")
            pred = dict.fromkeys(cs, 0)
        for n in cs:
            c = comps[n]
            if len(cs) == 1:
                block(n, c["b"][y * mx * c["h"] + x])
                continue
            for v in range(c["v"]):
                for u in range(c["h"]):
                    block(n, c["b"][(y * c["v"] + v) * mx * c["h"] + x * c["h"] + u])
    flush()
    return ops


def jpeg(w, h, samp, scans=None, ri=0, quality=6, pad=1, maxrun=32767, extra=b"", eoi=True):
    if SMALL:
        w, h = (w + 2) // 3, (h + 2) // 3
    hm, vm = max(s[0] for s in samp), max(s[1] for s in samp)
    mx, my = -(-w // (8 * hm)), -(-h // (8 * vm))
    q = [min(255, 2 + (k + 3) * quality // 6) for k in range(64)]
    comps = [{"h": a, "v": b, "b": blocks(picture(mx * 8 * a, my * 8 * b, n), mx * a, my * b, q)} for n, (a, b) in enumerate(samp)]
    prog = scans is not None
    scans = scans or [(list(range(len(samp))), 0, 63, 0, 0)]
    seg = lambda m, d: bytes([255, m]) + struct.pack(">H", len(d) + 2) + d
    out = b"\xff\xd8" + extra + seg(0xDB, b"\0" + bytes(q))
    out += seg(0xC2 if prog else 0xC0, struct.pack(">BHHB", 8, h, w, len(samp))
               + b"".join(bytes([n + 1, a << 4 | b, 0]) for n, (a, b) in enumerate(samp)))
    if ri:
        out += seg(0xDD, struct.pack(">H", ri))
    for scan in scans:
        ops = scan_ops(comps, mx, my, w, h, hm, vm, scan, prog, ri, maxrun)
        freq = {}
        for o in ops:
            if o != "R" and o[0]:
                t = freq.setdefault(o[0], {})
                t[o[1]] = t.get(o[1], 0) + 1
        table = {}
        for t, f in sorted(freq.items()):
            counts, order = code_lengths(f)
            table[t] = codes(counts, order)
            out += seg(0xC4, bytes([(t[0] == "a") << 4 | int(t[1])]) + bytes(counts) + bytes(order))
        cs, ss, se, ah, al = scan
        out += seg(0xDA, bytes([len(cs)]) + b"".join(bytes([c + 1, (c > 0) * 17]) for c in cs) + bytes([ss, se, ah << 4 | al]))
        acc, n, body, rst = 0, 0, bytearray(), 0

        def bits(v, k):
            nonlocal acc, n
            acc, n = acc << k | v, n + k
            while n >= 8:
                n -= 8
                body.append(acc >> n & 255)
                if body[-1] == 255:
                    body.append(0)
            acc &= (1 << n) - 1

        for o in ops + ["E"]:
            if o in ("R", "E"):
                if n:
                    bits((1 << 8 - n) - 1 if pad else 0, 8 - n)
                if o == "R":
                    body += bytes([255, 0xD0 + rst])
                    rst = (rst + 1) % 8
            elif o[0]:
                bits(*table[o[0]][o[1]])
            else:
                bits(o[1], o[2])
        out += bytes(body)
    return out + (b"\xff\xd9" if eoi else b"")


C420, C444, C422 = [(2, 2), (1, 1), (1, 1)], [(1, 1)] * 3, [(2, 1), (1, 1), (1, 1)]
FULL = [([0, 1, 2], 0, 0, 0, 1), ([0], 1, 5, 0, 2), ([2], 1, 63, 0, 1), ([1], 1, 63, 0, 1), ([0], 6, 63, 0, 2),
        ([0], 1, 63, 2, 1), ([0, 1, 2], 0, 0, 1, 0), ([2], 1, 63, 1, 0), ([1], 1, 63, 1, 0), ([0], 1, 63, 1, 0)]
SPLIT = [([0], 0, 0, 0, 0), ([1], 0, 0, 0, 0), ([2], 0, 0, 0, 0), ([0], 1, 63, 0, 0), ([1], 1, 63, 0, 0), ([2], 1, 63, 0, 0)]
base = jpeg(150, 101, C420)
prog = jpeg(150, 101, C420, FULL)
put("j-420.jpg", base)
put("j-prog.jpg", prog)
put("j-444.jpg", jpeg(97, 60, C444))
put("j-422-restart.jpg", jpeg(90, 75, C422, ri=3))
put("j-prog-restart.jpg", jpeg(90, 75, C422, FULL, ri=5))
put("j-prog-split.jpg", jpeg(70, 50, [(1, 2), (1, 1), (1, 1)], SPLIT, maxrun=7))
put("j-prog-shortruns.jpg", jpeg(130, 90, C420, FULL, quality=40, maxrun=3))
put("j-gray.jpg", jpeg(101, 77, [(1, 1)]))
put("j-gray-2x2.jpg", jpeg(101, 77, [(2, 2)]))
put("j-cmyk.jpg", jpeg(66, 49, [(1, 1)] * 4))
put("j-odd-sampling.jpg", jpeg(80, 70, [(3, 1), (1, 2), (2, 1)]))
put("j-pad0.jpg", jpeg(64, 64, C420, ri=1, pad=0))
put("j-tiny.jpg", jpeg(1, 1, C420))
put("j-tail.jpg", base + rng.randbytes(3000))
put("j-noeoi.jpg", jpeg(64, 64, C420, eoi=False))
small = jpeg(48, 40, C420)
put("j-thumb.jpg", jpeg(150, 101, C444, extra=b"\xff\xe1" + struct.pack(">H", len(small) + 10) + b"Exif\0\0II" + small))
for name, d in (("base", base), ("prog", prog)):
    put("k-%s-cut.jpg" % name, d[:len(d) * 2 // 3])
    put("k-%s-twice.jpg" % name, d + d)
    put("k-%s-hole.jpg" % name, d[:len(d) * 3 // 4] + bytes(200) + d[len(d) * 3 // 4 + 200:])
    for i in range(4):
        b = bytearray(d)
        for _ in range(3 ** i):
            b[rng.randrange(2, len(b))] ^= 1 << rng.randrange(8)
        put("k-%s-flip%d.jpg" % (name, i), bytes(b))

# ---------------- deflate ----------------

words = [bytes(rng.choice(b"etaoinshrdlucmfw") for _ in range(rng.randint(2, 9))) for _ in range(400)]
text = b" ".join(rng.choice(words) for _ in range(300 if SMALL else 6000))
xml = b"<w:document>" + b"".join(b"<w:p><w:r><w:t>%s</w:t></w:r></w:p>" % rng.choice(words) for _ in range(30 if SMALL else 900))


def deflate(data, level=6, wbits=-15, mem=8, strategy=0, flush=0):
    c = zlib.compressobj(level, zlib.DEFLATED, wbits, mem, strategy)
    if flush:
        return b"".join(c.compress(data[i:i + flush]) + c.flush(zlib.Z_SYNC_FLUSH) for i in range(0, len(data), flush)) + c.flush()
    return c.compress(data) + c.flush()


def gz(body, data, flags=0, extra=b""):
    return b"\x1f\x8b\x08" + bytes([flags]) + b"\0\0\0\0\0\x03" + extra + body + struct.pack("<II", zlib.crc32(data), len(data))


for lv in (1, 3, 4, 9):
    put("z-level%d.gz" % lv, gz(deflate(text, lv), text))
put("z-name.gz", gz(deflate(text), text, 0x1C, struct.pack("<H", 5) + b"extra" + b"name.txt\0" + b"comment\0"))
put("z-mem9.gz", gz(deflate(text, 6, -15, 9), text))
put("z-window.zz", deflate(text, 6, 10))
put("z-flush.zz", deflate(text, 6, 15, flush=len(text) // 7))
put("z-huffman.zz", deflate(text, 6, 15, 8, zlib.Z_HUFFMAN_ONLY))
put("z-fixed.zz", deflate(text, 6, 15, 8, zlib.Z_FIXED))
put("z-rle.zz", deflate(bytes(5000) + text, 6, 15, 8, zlib.Z_RLE))
put("z-stored.zz", deflate(text, 0, 15))
put("z-badsum.zz", deflate(text, 6, 15)[:-1] + b"?")


def archive(parts, method=zipfile.ZIP_DEFLATED):
    f = io.BytesIO()
    with zipfile.ZipFile(f, "w", method) as z:
        for name, data in parts:
            z.writestr(zipfile.ZipInfo(name, (2026, 1, 1, 0, 0, 0)), data, method)
    return f.getvalue()


def png(w, h, bpp, pixels, step=8192):
    chunk = lambda t, d: struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d))
    rows = b"".join(b"\1" + pixels[y * w * bpp:(y + 1) * w * bpp] for y in range(h))
    z = zlib.compress(rows, 9)
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, {1: 0, 3: 2, 4: 6}[bpp], 0, 0, 0))
            + b"".join(chunk(b"IDAT", z[i:i + step]) for i in range(0, len(z), step)) + chunk(b"IEND", b""))


PW, PH = (24, 12) if SMALL else (120, 90)
pic = png(PW, PH, 3, bytes((x * x * (c + 1) + y * 7) // 9 % 37 for y in range(PH) for x in range(PW) for c in range(3)),
          60 if SMALL else 1000)
put("z-picture.png", pic)
docx = archive([("[Content_Types].xml", b"<Types>" + xml[:len(xml) // 40]), ("word/document.xml", xml), ("word/media/image1.jpeg", base),
                ("word/media/image2.png", pic), ("empty", b""), ("word/styles.xml", xml[len(xml) // 7:len(xml) // 5])])
put("z-document.docx", docx)
put("z-stored.zip", archive([("a.jpg", prog), ("b.docx", docx)], zipfile.ZIP_STORED))
put("z-nested.zip", archive([("inner.docx", docx), ("again.zip", archive([("inner.docx", docx)]))]))
put("z-nested.gz", gzip.compress(docx, 6, mtime=0))
bad = bytearray(docx)
for _ in range(12):
    bad[rng.randrange(len(bad))] ^= 1 << rng.randrange(8)
put("y-flipped.docx", bytes(bad))
put("y-cut.docx", docx[:len(docx) // 2])
b = bytearray(pic)
b[len(b) // 2] ^= 4
put("y-badcrc.png", bytes(b))
