#!/usr/bin/env python3
"""benchmark.py — ratio / throughput / Weissman score for pied-piper vs baselines.

Weissman score: W = alpha * (r / r_bar) * (ln T_bar / ln T)
  alpha = 1, baseline = gzip -6, T = median COMPRESSION wall time in ms.
  By construction gzip -6 anchors at W = 1.0.
Declared limitations (inherent to the metric): the score changes with the
time unit; times must exceed 1 ms (guarded); compression time only.

Methodology: every tool is measured identically — full process wall time
(median of >=3 runs, first run discarded as warm-up), same files, same machine.
Round-trip is verified bit-exact for EVERY tool before its numbers count.
"""
import json
import math
import os
import shutil
import statistics
import subprocess
import sys
import tempfile
import time

HERE = os.path.dirname(os.path.abspath(__file__))
CORPUS = os.path.join(HERE, "corpus")
PP = os.path.join(HERE, "..", "pp")
REPS = 5


def run(cmd, **kw):
    return subprocess.run(cmd, check=True, capture_output=True, **kw)


def timed(cmd):
    """Median wall time (ms) of REPS runs, first extra run discarded."""
    times = []
    for i in range(REPS + 1):
        t0 = time.perf_counter()
        run(cmd)
        dt = (time.perf_counter() - t0) * 1000.0
        if i > 0:
            times.append(dt)
    return statistics.median(times)


class Tool:
    def __init__(self, name, comp_cmd, decomp_cmd, ext):
        self.name, self.comp_cmd, self.decomp_cmd, self.ext = name, comp_cmd, decomp_cmd, ext

    def available(self):
        exe = self.comp_cmd[0]
        return os.path.exists(exe) or shutil.which(exe) is not None


def tools_for(codec, td):
    def pp_tool(k):
        return Tool(f"pp({k})",
                    [PP, "c", "-q", "-k", k], [PP, "d", "-q"], ".pp")
    out = [pp_tool(codec)]
    if codec == "ts":
        out.append(pp_tool("lz"))  # show what the TS model buys vs generic LZ
    out += [
        Tool("gzip -6", ["gzip", "-6", "-k", "-f"], ["gzip", "-d", "-k", "-f"], ".gz"),
        Tool("zstd -3", ["zstd", "-3", "-q", "-f"], ["zstd", "-d", "-q", "-f"], ".zst"),
        Tool("lz4 -1", ["lz4", "-1", "-q", "-f"], ["lz4", "-d", "-q", "-f"], ".lz4"),
    ]
    _ = td
    return [t for t in out if t.available()]


def bench_file(path, codec, td):
    orig = os.path.getsize(path)
    base = os.path.join(td, os.path.basename(path))
    shutil.copy(path, base)
    rows = []
    for tool in tools_for(codec, td):
        comp = base + tool.ext
        dec = comp + ".out"
        if tool.name.startswith("pp"):
            ccmd = tool.comp_cmd + [base, comp]
            dcmd = tool.decomp_cmd + [comp, dec]
        else:
            # gzip/zstd/lz4 write alongside input; normalize via copies
            ccmd = tool.comp_cmd + [base]
            dcmd = None  # handled below
        # verify round-trip once
        run(ccmd)
        if tool.name.startswith("pp"):
            run(dcmd)
            rt = dec
        else:
            tmpc = base + tool.ext
            rtdir = os.path.join(td, "rt")
            os.makedirs(rtdir, exist_ok=True)
            rtc = os.path.join(rtdir, os.path.basename(tmpc))
            shutil.copy(tmpc, rtc)
            run(tool.decomp_cmd + [rtc])
            rt = rtc[: -len(tool.ext)]
        with open(base, "rb") as a, open(rt, "rb") as b:
            if a.read() != b.read():
                print(f"!! {tool.name} round-trip FAILED on {path}", file=sys.stderr)
                continue
        csize = os.path.getsize(comp if tool.name.startswith("pp") else base + tool.ext)
        ct = timed(ccmd)
        dt = timed(dcmd) if dcmd else None
        rows.append({
            "tool": tool.name, "orig": orig, "comp": csize,
            "ratio": orig / csize if csize else 0.0,
            "ct_ms": ct, "c_mbs": orig / 1e6 / (ct / 1000.0),
            "dt_ms": dt,
        })
    # Weissman vs gzip -6
    gz = next((r for r in rows if r["tool"] == "gzip -6"), None)
    for r in rows:
        if gz and r["ct_ms"] > 1.0 and gz["ct_ms"] > 1.0:
            r["weissman"] = (r["ratio"] / gz["ratio"]) * (math.log(gz["ct_ms"]) / math.log(r["ct_ms"]))
        else:
            r["weissman"] = None
    return rows


def main():
    if not os.path.isdir(CORPUS):
        print("run gen_corpus.py first", file=sys.stderr)
        return 1
    manifest = json.load(open(os.path.join(CORPUS, "MANIFEST.json")))
    results = {}
    with tempfile.TemporaryDirectory() as td:
        for fname, meta in manifest.items():
            path = os.path.join(CORPUS, fname)
            rows = bench_file(path, meta["codec"], td)
            results[fname] = {"meta": meta, "rows": rows}
            print(f"\n### {fname}  ({meta['origin']}, {meta['bytes']:,} B)")
            print("| tool | comp bytes | ratio | comp ms | MB/s | decomp ms | Weissman |")
            print("|---|---:|---:|---:|---:|---:|---:|")
            for r in rows:
                w = f"{r['weissman']:.3f}" if r["weissman"] else "n/a"
                d = f"{r['dt_ms']:.1f}" if r["dt_ms"] else "-"
                print(f"| {r['tool']} | {r['comp']:,} | {r['ratio']:.3f}x | "
                      f"{r['ct_ms']:.1f} | {r['c_mbs']:.0f} | {d} | {w} |")
    with open(os.path.join(HERE, "results.json"), "w") as f:
        json.dump(results, f, indent=2)
    print("\nsaved bench/results.json")
    print("Weissman: alpha=1, baseline gzip -6, T = median compression ms "
          "(unit-dependent by the metric's own definition).")
    return 0


if __name__ == "__main__":
    sys.exit(main())
