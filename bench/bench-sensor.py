#!/usr/bin/env python3
"""bench-sensor.py — pp against numeric codecs on measurements from real plants.

  bench-sensor.py fetch                     download the corpus, check SHA-256
  bench-sensor.py run  <out.csv> [options]  numbers: every tool gets the same columns
  bench-sensor.py text <out.csv> [options]  the CSV files themselves, byte for byte
  bench-sensor.py table <csv>...            totals, as in the report

Options: -g NAME  only this table (repeatable)      -t TOOL  only this tool
         --alp FILE  alp-shim.so (see alp-shim.cpp) --zli FILE  OpenZL's command

Needs numpy, pyarrow, pcodec, zstandard, and `pp` built by make.

What is held equal: the input is the same 64-bit values, already in memory (pp
and zli, being commands, read and write /dev/shm); one thread; each column is
compressed on its own where the tool works on columns; time is the best of
three, or of one where a single pass takes longer than ten seconds. Everything
is restored and compared bit by bit, and a tool that fails that is an error.
Sizes include whatever the tool's own format needs to be read back.
"""
import argparse
import csv
import ctypes
import hashlib
import json
import lzma
import os
import re
import subprocess
import sys
import tempfile
import time
import urllib.request

HERE = os.path.dirname(os.path.abspath(__file__))
DATA = os.path.join(HERE, "corpus", "sensor")
LIMIT = 600                                     # seconds; training goes on past --max-time-secs
PP = os.environ.get("PP", os.path.join(HERE, "..", "pp"))


def corpus():
    return json.load(open(os.path.join(HERE, "sensor-corpus.json")))["files"]


def sha(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for b in iter(lambda: f.read(1 << 20), b""):
            h.update(b)
    return h.hexdigest()


def fetch():
    os.makedirs(DATA, exist_ok=True)
    bad = 0
    for e in corpus():
        p = os.path.join(DATA, e["file"])
        if not os.path.exists(p):
            print("fetching", e["file"], flush=True)
            urllib.request.urlretrieve(e["url"], p + ".part")
            os.replace(p + ".part", p)
        if sha(p) != e["sha256"]:
            print("WRONG SHA-256:", e["file"])
            bad = 1
    print("corpus ready" if not bad else "corpus damaged, or changed at the source")
    return bad


def load(e):
    """-> list of (name, array): int64 for time stamps, float64 for the rest."""
    import numpy as np
    import pyarrow as pa
    import pyarrow.csv as pc
    import pyarrow.parquet as pq
    p = os.path.join(DATA, e["file"])
    if e["kind"] == "noaa":                     # "+0022,5" is 2.2 degrees, quality 5
        out = []
        rows = list(csv.DictReader(open(p, newline="")))
        t = np.array([r["DATE"] for r in rows], "datetime64[s]").astype("i8")
        out.append(("DATE", t))
        for name, field, at, none, scale in (("TMP", "TMP", 0, "9999", 10), ("DEW", "DEW", 0, "9999", 10),
                                             ("SLP", "SLP", 0, "99999", 10), ("WDIR", "WND", 0, "999", 1),
                                             ("WSPD", "WND", 3, "9999", 10), ("VIS", "VIS", 0, "999999", 1)):
            v = [r[field].split(",")[at] for r in rows]
            out.append((name, np.array([np.nan if x.strip("+-") == none or not x else int(x) / scale for x in v])))
        return out
    t = pq.read_table(p) if e["kind"] == "parquet" else pc.read_csv(p)
    if "rows" in e:
        t = t.slice(0, e["rows"])
    out = []
    for n in t.schema.names:
        c = t[n].combine_chunks() if t[n].num_chunks != 1 else t[n].chunk(0)
        if pa.types.is_timestamp(c.type):
            assert c.null_count == 0
            out.append((n, c.cast(pa.int64()).to_numpy(zero_copy_only=False).copy()))
        else:
            out.append((n, c.cast(pa.float64()).to_numpy(zero_copy_only=False).copy()))
    return out


# --- tools. Each: compress(columns) -> (blob, seconds), restore(blob) -> (columns, seconds) ---

def clock(f):
    t = time.perf_counter()
    r = f()
    return r, time.perf_counter() - t


class Bytes:
    """A general compressor over the columns, one after the other."""
    def __init__(self, comp, dec):
        self.comp, self.dec = comp, dec

    def compress(self, cols):
        raw = b"".join(a.tobytes() for _, a in cols)
        return clock(lambda: self.comp(raw))

    def restore(self, blob, cols):
        import numpy as np
        raw, s = clock(lambda: self.dec(blob))
        out, at = [], 0
        for _, a in cols:
            out.append(np.frombuffer(raw, a.dtype, a.size, at))
            at += a.nbytes
        return out, s

    size = staticmethod(len)


class PerColumn:
    def compress(self, cols):
        return clock(lambda: [self.one(a) for _, a in cols])

    def restore(self, blob, cols):
        return clock(lambda: [self.back(b, a) for b, (_, a) in zip(blob, cols)])

    @staticmethod
    def size(blob):
        return sum(len(b) for b in blob)


class Pcodec(PerColumn):
    def __init__(self, level):
        from pcodec import ChunkConfig, standalone
        self.lib, self.cfg = standalone, ChunkConfig(compression_level=level)

    def one(self, a):
        return self.lib.simple_compress(a, self.cfg)

    def back(self, b, a):
        return self.lib.simple_decompress(b)


class Alp(PerColumn):
    def __init__(self, path):
        self.lib = ctypes.CDLL(os.path.abspath(path))
        self.lib.alp_max.restype = self.lib.alp_compress.restype = ctypes.c_size_t

    def compress(self, cols):                   # ALP is for floating point only
        import numpy as np
        cols = [(n, a.astype("f8")) for n, a in cols]
        room = [np.ones(self.lib.alp_max(ctypes.c_size_t(a.size)), "u1") for _, a in cols]
        n, s = clock(lambda: [self.lib.alp_compress(a.ctypes, ctypes.c_size_t(a.size), o.ctypes)
                              for (_, a), o in zip(cols, room)])
        return [o[:k] for o, k in zip(room, n)], s

    def restore(self, blob, cols):
        import numpy as np
        out = [np.ones(a.size) for _, a in cols]
        _, s = clock(lambda: [self.lib.alp_restore(b.ctypes, o.ctypes, ctypes.c_size_t(o.size))
                              for b, o in zip(blob, out)])
        return [o.astype(a.dtype) for o, (_, a) in zip(out, cols)], s


class Parquet:
    def __init__(self, level, **kw):
        self.kw = dict(compression="zstd", compression_level=level, row_group_size=1 << 20, **kw)

    def compress(self, cols):
        import pyarrow as pa
        import pyarrow.parquet as pq
        t = pa.table({"c%d" % i: a for i, (_, a) in enumerate(cols)})
        kw = dict(self.kw)
        if kw.pop("split", False):              # byte-stream split, and deltas for the time stamps
            kw.update(use_dictionary=False, column_encoding={
                "c%d" % i: "DELTA_BINARY_PACKED" if a.dtype.kind == "i" else "BYTE_STREAM_SPLIT"
                for i, (_, a) in enumerate(cols)})

        def go():
            sink = pa.BufferOutputStream()
            pq.write_table(t, sink, **kw)
            return sink.getvalue()
        return clock(go)

    def restore(self, blob, cols):
        import pyarrow.parquet as pq
        t, s = clock(lambda: pq.read_table(blob, use_threads=False))
        return [t["c%d" % i].combine_chunks().to_numpy(zero_copy_only=False) if t["c%d" % i].num_chunks != 1
                else t["c%d" % i].chunk(0).to_numpy(zero_copy_only=False) for i in range(len(cols))], s

    size = staticmethod(len)


class Pp:
    """The command itself. `rows`: one file with the rows of the table one after
    the other, which lets it see how columns follow each other; otherwise one
    file per column. Times are those it reports: reading, coding, writing."""
    def __init__(self, rows, *flags):
        self.rows, self.flags = rows, flags

    @staticmethod
    def run(*args):
        r = subprocess.run([PP, *args], capture_output=True, text=True)
        if r.returncode:
            sys.exit("pp: " + r.stderr)
        return float(re.search(r"([\d.]+) ms", r.stdout + r.stderr).group(1)) / 1000

    def compress(self, cols):
        import numpy as np
        parts = [np.stack([a.astype("f8") for _, a in cols], 1)] if self.rows else [a.astype("f8") for _, a in cols]
        blob, total = [], 0
        with tempfile.TemporaryDirectory(dir="/dev/shm") as d:
            for a in parts:
                a.tofile(d + "/a.f64")
                total += self.run("c", "--no-verify", "-t", "1", "-k", "ts", *self.flags, d + "/a.f64", d + "/a.pp")
                blob.append(open(d + "/a.pp", "rb").read())
        return blob, total

    def restore(self, blob, cols):
        import numpy as np
        out, total = [], 0
        with tempfile.TemporaryDirectory(dir="/dev/shm") as d:
            for b in blob:
                open(d + "/a.pp", "wb").write(b)
                total += self.run("d", "-t", "1", d + "/a.pp", d + "/a.f64")
                out.append(np.fromfile(d + "/a.f64", "f8"))
        if self.rows:
            t = out[0].reshape(-1, len(cols))
            out = [t[:, i] for i in range(len(cols))]
        return [o.astype(a.dtype) for o, (_, a) in zip(out, cols)], total

    size = staticmethod(PerColumn.size)


class OpenZL:
    """The way its manual gives for tables: a Parquet file without encodings or
    compression goes through the parquet profile, trained on that same file. The
    trained compressor is not counted, nor are the two minutes it may take. Times are those of `zli benchmark`."""
    def __init__(self, zli, seconds, profile="parquet"):
        self.zli, self.seconds, self.profile, self.trained = os.path.abspath(zli), seconds, profile, 0

    def cmd(self, *a):
        try:
            r = subprocess.run([self.zli, *a], capture_output=True, text=True, timeout=LIMIT)
        except subprocess.TimeoutExpired:
            raise RuntimeError("zli %s: stopped after %d s" % (a[0], LIMIT))
        if r.returncode:
            raise RuntimeError("zli %s: %s" % (a[0], (r.stderr + r.stdout)[-300:]))
        return r.stdout + r.stderr

    def file(self, path, raw):
        """-> blob, seconds to compress, seconds to restore"""
        out = path + ".zl"
        t = time.perf_counter()
        how = ("--profile", self.profile)
        if self.seconds:
            os.mkdir(path + ".d")               # it wants a directory of samples
            os.link(path, path + ".d/" + os.path.basename(path))
            self.cmd("train", path + ".d", *how, "-o", path + ".zc", "-f", "--max-time-secs", str(self.seconds))
            how = ("--compressor", path + ".zc")
            self.trained = time.perf_counter() - t
        self.cmd("compress", path, *how, "-o", out, "-f")
        self.cmd("decompress", out, "-o", path + ".back", "-f")
        if open(path + ".back", "rb").read() != raw:
            raise RuntimeError("zli: comes back different")
        speeds = re.findall(r"([\d.]+) MB/s", self.cmd("benchmark", path, *how))
        mb = len(raw) / 1e6
        return open(out, "rb").read(), mb / float(speeds[-2]), mb / float(speeds[-1])

    def compress(self, cols):
        import pyarrow as pa
        import pyarrow.parquet as pq
        with tempfile.TemporaryDirectory(dir="/dev/shm") as d:
            p = d + "/t.parquet"
            pq.write_table(pa.table({"c%d" % i: pa.array(a) for i, (_, a) in enumerate(cols)}), p,
                           compression="none", use_dictionary=False, write_statistics=False, data_page_version="1.0")
            blob, c, self.back_s = self.file(p, open(p, "rb").read())
        return blob, c

    def restore(self, blob, cols):              # compared in file()
        return [a for _, a in cols], self.back_s

    size = staticmethod(len)


def tools(o):
    import zstandard

    def zs(level):
        return Bytes(zstandard.ZstdCompressor(level=level).compress, zstandard.ZstdDecompressor().decompress)
    t = {
        "pp": lambda: Pp(True), "pp, by column": lambda: Pp(False),
        "pp -x": lambda: Pp(True, "-x"), "pp -x, by column": lambda: Pp(False, "-x"),
        "pcodec 8": lambda: Pcodec(8), "pcodec 12": lambda: Pcodec(12),
        "parquet zstd 3": lambda: Parquet(3), "parquet zstd 19": lambda: Parquet(19),
        "parquet split zstd 3": lambda: Parquet(3, split=True), "parquet split zstd 19": lambda: Parquet(19, split=True),
        "zstd 3": lambda: zs(3), "zstd 19": lambda: zs(19),
        "xz 9e": lambda: Bytes(lambda b: lzma.compress(b, preset=9 | lzma.PRESET_EXTREME), lzma.decompress),
    }
    if o.alp:
        t["alp"] = lambda: Alp(o.alp)
    if o.zli:
        t["openzl"] = lambda: OpenZL(o.zli, 0)
        t["openzl, trained"] = lambda: OpenZL(o.zli, 120)
    return t


FIELDS = ["table", "tool", "bytes", "out_bytes", "ratio", "compress_mb_s", "restore_mb_s", "note"]


def run(o):
    rows = Out(o.out)
    for e in corpus():
        if o.g and e["name"] not in o.g:
            continue
        cols = load(e)
        raw = sum(a.nbytes for _, a in cols)
        for name, make in tools(o).items():
            if o.t and name not in o.t:
                continue
            tool, note = make(), ""
            try:
                blob, c = tool.compress(cols)
                back, r = tool.restore(blob, cols)
            except RuntimeError as x:
                print("%s, %s: %s" % (e["name"], name, x), file=sys.stderr)
                rows.append(dict(table=e["name"], tool=name, bytes=raw, note="failed"))
                continue
            for (n, a), b in zip(cols, back):
                if a.tobytes() != b.tobytes():
                    sys.exit("%s, %s: column %s comes back different" % (e["name"], name, n))
            if not isinstance(tool, OpenZL):
                for _ in range(2):
                    if c < 10:
                        c = min(c, tool.compress(cols)[1])
                    if r < 10:
                        r = min(r, tool.restore(blob, cols)[1])
            else:
                note = "trained %.0f s" % tool.trained if tool.trained else ""
            n = tool.size(blob)
            rows.append(dict(table=e["name"], tool=name, bytes=raw, out_bytes=n, ratio="%.3f" % (raw / n),
                             compress_mb_s="%.2f" % (raw / c / 1e6), restore_mb_s="%.2f" % (raw / r / 1e6), note=note))
            print("%-20s %-22s %10d -> %9d  %7.3fx  %9.2f %9.2f MB/s %s"
                  % (e["name"], name, raw, n, raw / n, raw / c / 1e6, raw / r / 1e6, note), flush=True)


def text(o):
    """The files as they are: what someone gets who has CSV and wants it back."""
    import zstandard
    rows = Out(o.out)
    for e in corpus():
        if e["kind"] == "parquet" or o.g and e["name"] not in o.g:
            continue
        raw = open(os.path.join(DATA, e["file"]), "rb").read()

        def pp(*flags):
            def go():
                with tempfile.TemporaryDirectory(dir="/dev/shm") as d:
                    open(d + "/a", "wb").write(raw)
                    c = Pp.run("c", "--no-verify", "-t", "1", *flags, d + "/a", d + "/a.pp")
                    r = Pp.run("d", "-t", "1", d + "/a.pp", d + "/b")
                    assert open(d + "/b", "rb").read() == raw
                    return os.path.getsize(d + "/a.pp"), c, r
            return go

        def lib(comp, dec):
            def go():
                b, c = clock(lambda: comp(raw))
                x, r = clock(lambda: dec(b))
                assert x == raw
                return len(b), c, r
            return go

        def zl(seconds):
            with tempfile.TemporaryDirectory(dir="/dev/shm") as d:
                open(d + "/a.csv", "wb").write(raw)
                b, c, r = OpenZL(o.zli, seconds, "csv").file(d + "/a.csv", raw)
                return len(b), c, r
        todo = {"pp": pp("-k", "lz"), "pp -x": pp("-x", "-k", "lz"), "pp -x -b 64": pp("-x", "-k", "lz", "-b", "64"),
                "zstd 19": lib(zstandard.ZstdCompressor(level=19).compress, zstandard.ZstdDecompressor().decompress),
                "xz 9e": lib(lambda b: lzma.compress(b, preset=9 | lzma.PRESET_EXTREME), lzma.decompress)}
        if o.zli:
            todo["openzl"] = lambda: zl(0)
            todo["openzl, trained"] = lambda: zl(120)
        for name, go in todo.items():
            if o.t and name not in o.t:
                continue
            try:
                n, c, r = go()
            except RuntimeError as x:
                print("%s, %s: %s" % (e["name"], name, x), file=sys.stderr)
                rows.append(dict(table=e["name"], tool=name, bytes=len(raw), note="failed"))
                continue
            rows.append(dict(table=e["name"], tool=name, bytes=len(raw), out_bytes=n, ratio="%.3f" % (len(raw) / n),
                             compress_mb_s="%.2f" % (len(raw) / c / 1e6), restore_mb_s="%.2f" % (len(raw) / r / 1e6), note="csv"))
            print("%-20s %-14s %10d -> %9d  %7.3fx  %9.2f %9.2f MB/s"
                  % (e["name"], name, len(raw), n, len(raw) / n, len(raw) / c / 1e6, len(raw) / r / 1e6), flush=True)


class Out(list):
    """Rows, on disk as soon as they are known: a run takes hours."""
    def __init__(self, path):
        self.f = open(path, "w", newline="")
        self.w = csv.DictWriter(self.f, FIELDS, lineterminator="\n")
        self.w.writeheader()

    def append(self, row):
        self.w.writerow(row)
        self.f.flush()


def table(paths):
    rows = [r for p in paths for r in csv.DictReader(open(p)) if r["out_bytes"]]
    names = list(dict.fromkeys(r["tool"] for r in rows))
    every = {r["table"] for r in rows}
    print("%-24s %5s %12s %8s %10s %10s" % ("tool", "files", "bytes", "ratio", "comp MB/s", "rest MB/s"))
    for n in names:
        x = [r for r in rows if r["tool"] == n]
        raw, out = (sum(int(r[k]) for r in x) for k in ("bytes", "out_bytes"))
        c, d = (raw / sum(int(r["bytes"]) / float(r[k]) for r in x) for k in ("compress_mb_s", "restore_mb_s"))
        print("%-24s %5d %12d %7.3fx %10.2f %10.2f%s"
              % (n, len(x), out, raw / out, c, d, "" if len(x) == len(every) else "  (not all tables)"))


def main():
    a = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    a.add_argument("what", choices=["fetch", "run", "text", "table"])
    a.add_argument("out", nargs="*")
    a.add_argument("-g", action="append")
    a.add_argument("-t", action="append")
    a.add_argument("--alp")
    a.add_argument("--zli")
    o = a.parse_args()
    if o.what == "fetch":
        sys.exit(fetch())
    if o.what == "table":
        return table(o.out)
    if len(o.out) != 1:
        a.error("where should the results go?")
    o.out = o.out[0]
    {"run": run, "text": text}[o.what](o)


if __name__ == "__main__":
    main()
