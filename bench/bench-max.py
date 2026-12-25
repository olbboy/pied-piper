#!/usr/bin/env python3
"""bench-max.py — reproducible measurements of the -x, mp3, jpg and zip modes.

Every input is named by its SHA-256 in max-corpus.json, and every archive pp
writes is a pure function of the input, so a result can be checked rather than
believed:

  bench-max.py fetch            download the corpus into bench/corpus/max
  bench-max.py fetch DIR        take whatever matches from DIR instead
  bench-max.py run  OUT.csv     measure everything that is present
  bench-max.py check RUN.csv    compress again and compare archive hashes

`run` restores every archive and compares hashes before it writes a row. Sizes
and hashes of pp's archives are exact and machine independent. Times are one run each with
several processes side by side (-j), which is good for an order of magnitude and
nothing finer.

Telemetry inputs are the first bytes of the files `make corpus` generates, and
video inputs are frames decoded from public H.264 clips, which needs ffmpeg but
gives the same pixels with any version of it.

The PP environment variable names another build of pp to use, so `check` can
show that a different compiler or machine writes the same archives.

-g GROUP limits any of them to one group of the corpus, -j sets how many files
go at once (default: one per CPU).
"""
import argparse
import csv
import hashlib
import json
import os
import shutil
import subprocess
import sys
import tempfile
import time
import urllib.request
from concurrent.futures import ThreadPoolExecutor

HERE = os.path.dirname(os.path.abspath(__file__))
PP = os.path.abspath(os.environ.get("PP", os.path.join(HERE, "..", "pp")))
CORPUS = os.path.join(HERE, "corpus", "max")
FIELDS = ["group", "name", "bytes", "sha256", "tuned_on", "tool", "out_bytes",
          "saved_pct", "out_sha256", "compress_s", "restore_s"]


def sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for part in iter(lambda: f.read(1 << 20), b""):
            h.update(part)
    return h.hexdigest()


def manifest(group):
    with open(os.path.join(HERE, "max-corpus.json")) as f:
        return [e for e in json.load(f) if group in (None, e["group"])]


def present(group):
    """Entries whose file is there and is the right one."""
    out = []
    for e in manifest(group):
        path = os.path.join(CORPUS, e["name"])
        if os.path.exists(path) and sha256(path) == e["sha256"]:
            out.append((e, path))
        else:
            print("absent: " + e["name"], file=sys.stderr)
    return out


# ---------------- fetch ----------------

def open_source(src, cache):
    """Directory holding what a source delivers, downloaded once."""
    key = json.dumps({k: v for k, v in src.items() if k not in ("path", "frames")}, sort_keys=True)
    root = os.path.join(cache, hashlib.sha256(key.encode()).hexdigest()[:16])
    if os.path.isdir(root):
        return root
    tmp = root + ".part"
    os.makedirs(tmp)
    if "pypi" in src:
        cmd = [sys.executable, "-m", "pip", "download", "-q", "--no-deps",
               "--only-binary=:all:", "-d", tmp]
        if "platform" in src:
            cmd += ["--platform", src["platform"], "--python-version", src["python"]]
        subprocess.run(cmd + [src["pypi"]], check=True, capture_output=True)
        got = os.path.join(tmp, os.listdir(tmp)[0])
    else:
        got = os.path.join(tmp, "download")
        req = urllib.request.Request(src["url"], headers={"User-Agent": "bench-max"})
        with urllib.request.urlopen(req, timeout=120) as r, open(got, "wb") as f:
            shutil.copyfileobj(r, f)
    if "path" in src:
        box = os.path.join(tmp, "x")
        os.makedirs(box)
        if src.get("url", "").endswith(".deb"):
            subprocess.run(["dpkg-deb", "-x", got, box], check=True)
        else:
            shutil.unpack_archive(got, box, "gztar" if src.get("url", "").endswith(".tgz") else "zip")
    os.rename(tmp, root)
    return root


def obtain(e, dest, cache):
    src = e["source"]
    if "generated" in src:
        with open(os.path.join(HERE, "corpus", src["generated"]), "rb") as f:
            data = f.read(e["bytes"])
        with open(dest, "wb") as f:
            f.write(data)
        return
    root = open_source(src, cache)
    if "path" in src:
        path = os.path.join(root, "x", src["path"])
    elif "pypi" in src:                              # the package itself
        path = os.path.join(root, os.listdir(root)[0])
    else:
        path = os.path.join(root, "download")
    if "frames" in src:
        first, count = src["frames"]
        subprocess.run(["ffmpeg", "-v", "error", "-y", "-i", path, "-vf",
                        "select=gte(n\\,%d)" % first, "-fps_mode", "passthrough", "-frames:v", str(count),
                        "-pix_fmt", "yuv420p", "-f", "rawvideo", dest],
                       check=True, stdin=subprocess.DEVNULL)
    else:
        shutil.copyfile(path, dest)


def cmd_fetch(args):
    os.makedirs(CORPUS, exist_ok=True)
    want = {e["sha256"]: e for e in manifest(args.group)}
    for e in list(want.values()):
        path = os.path.join(CORPUS, e["name"])
        if os.path.exists(path) and sha256(path) == e["sha256"]:
            del want[e["sha256"]]
    if args.path:
        sizes = {e["bytes"] for e in want.values()}
        for d, _, names in os.walk(args.path):
            for n in names:
                p = os.path.join(d, n)
                if os.path.isfile(p) and os.path.getsize(p) in sizes:
                    e = want.pop(sha256(p), None)
                    if e:
                        shutil.copyfile(p, os.path.join(CORPUS, e["name"]))
    else:
        with tempfile.TemporaryDirectory() as cache:
            for e in list(want.values()):
                dest = os.path.join(CORPUS, e["name"])
                try:
                    obtain(e, dest + ".part", cache)
                    if sha256(dest + ".part") != e["sha256"]:
                        os.remove(dest + ".part")
                        raise ValueError("the source now holds a different file")
                    os.rename(dest + ".part", dest)
                    del want[e["sha256"]]
                except (OSError, ValueError, subprocess.CalledProcessError) as err:
                    print("cannot fetch %s: %s" % (e["name"], err), file=sys.stderr)
    print("%d of %d files present" % (len(manifest(args.group)) - len(want),
                                      len(manifest(args.group))))
    return 1 if want else 0


# ---------------- run and check ----------------

def pp_flags(e, best):
    if e["codec"] == "vid":
        return (["-x"] if best else []) + ["-g", e["geometry"]]
    if e["codec"] in ("mp3", "jpg", "zip"):
        return ["-k", e["codec"] if best else "lz"]
    return (["-x"] if best else []) + ["-k", e["codec"]]


def tools(e):
    for best in (True, False):
        flags = pp_flags(e, best)
        yield "pp " + " ".join("vid" if f == "-g" else f for f in flags if f != e.get("geometry")), \
            [PP, "c", "-q", "-t", "1", "--no-verify"] + flags + ["{in}", "{out}"], \
            [PP, "d", "-q", "-t", "1", "{out}", "{back}"]
    if e["codec"] == "vid" and shutil.which("ffmpeg"):
        raw = ["-f", "rawvideo", "-pix_fmt", "yuv420p", "-s", e["geometry"]]
        for name, opts in (("ffv1", ["-c:v", "ffv1", "-level", "3", "-coder", "1", "-context", "1", "-g", "300"]),
                           ("x264 veryslow", ["-c:v", "libx264", "-preset", "veryslow", "-qp", "0"])):
            yield name, ["ffmpeg", "-v", "error", "-y"] + raw + ["-i", "{in}", "-threads", "1"] + opts + \
                ["-f", "matroska", "{out}"], \
                ["ffmpeg", "-v", "error", "-y", "-i", "{out}", "-pix_fmt", "yuv420p", "-f", "rawvideo", "{back}"]
    if e["codec"] == "jpg" and shutil.which("cjxl"):
        yield "cjxl -e 9", ["sh", "-c", "cp '{in}' '{dir}/f.jpg' && cjxl --quiet --lossless_jpeg=1 -e 9 '{dir}/f.jpg' "
                            "'{dir}/f.jxl' && mv '{dir}/f.jxl' '{out}'"], \
            ["sh", "-c", "cp '{out}' '{dir}/g.jxl' && djxl --quiet '{dir}/g.jxl' '{dir}/g.jpg' && mv '{dir}/g.jpg' '{back}'"]
    sh = "cat < '{in}' | %s > '{out}'"
    if shutil.which("xz"):
        yield "xz -9e", ["sh", "-c", sh % "xz -9e -T1 -c"], ["sh", "-c", "xz -dc < '{out}' > '{back}'"]
    if shutil.which("zstd"):
        yield "zstd -19 --ultra", ["sh", "-c", sh % "zstd -q --ultra -19 -c"], \
            ["sh", "-c", "zstd -q -dc < '{out}' > '{back}'"]
    if e["group"] in ("general", "packed") and shutil.which("zpaq"):
        yield "zpaq -m5", ["sh", "-c", "cp '{in}' '{dir}/f' && cd '{dir}' && zpaq a z.zpaq f -m5 -t1 "
                           ">/dev/null 2>&1 && mv z.zpaq '{out}'"], \
            ["sh", "-c", "cd '{dir}' && rm f && mv '{out}' z.zpaq && zpaq x z.zpaq -t1 "
             ">/dev/null 2>&1 && mv f '{back}'"]


def measure(job):
    e, path, name, comp, dec = job
    with tempfile.TemporaryDirectory() as td:
        names = {"{in}": path, "{out}": td + "/o", "{back}": td + "/b", "{dir}": td}

        def fill(cmd):
            res = []
            for a in cmd:
                for k, v in names.items():
                    a = a.replace(k, v)
                res.append(a)
            return res

        t0 = time.perf_counter()
        subprocess.run(fill(comp), check=True, stdin=subprocess.DEVNULL)
        t1 = time.perf_counter()
        size, digest = os.path.getsize(td + "/o"), sha256(td + "/o")
        t2 = time.perf_counter()
        subprocess.run(fill(dec), check=True, stdin=subprocess.DEVNULL)
        t3 = time.perf_counter()
        if sha256(td + "/b") != e["sha256"]:
            raise SystemExit("%s: %s did not restore the original" % (name, e["name"]))
    return {"group": e["group"], "name": e["name"], "bytes": e["bytes"], "sha256": e["sha256"],
            "tuned_on": int(e["tuned_on"]), "tool": name, "out_bytes": size,
            "saved_pct": "%.2f" % (100 - 100 * size / e["bytes"]),
            "out_sha256": digest if name.startswith("pp") else "",
            "compress_s": "%.2f" % (t1 - t0), "restore_s": "%.2f" % (t3 - t2)}


def cmd_run(args):
    if args.path is None:
        raise SystemExit("run needs the name of the CSV to write")
    jobs = [(e, p, *t) for e, p in present(args.group) for t in tools(e)]
    order = {(j[0]["name"], j[2]): i for i, j in enumerate(jobs)}
    jobs.sort(key=lambda j: -j[0]["bytes"] * (10 if "-x" in j[2] or j[2][-3:] in ("mp3", "jpg", "zip") else 1))
    with ThreadPoolExecutor(args.jobs) as pool:
        rows = sorted(pool.map(measure, jobs), key=lambda r: order[r["name"], r["tool"]])
    with open(args.path, "w", newline="") as f:
        w = csv.DictWriter(f, FIELDS, lineterminator="\n")
        w.writeheader()
        w.writerows(rows)
    summary(rows)
    return 0


def summary(rows):
    sets = [(g, None) for g in dict.fromkeys(r["group"] for r in rows)] + \
        [("mp3, not tuned on", 0)] * any(r["group"].startswith("mp3") for r in rows)
    print("%-20s %-18s %5s %12s %12s %8s" % ("group", "tool", "files", "bytes", "packed", "saved"))
    for g, flag in sets:
        for t in dict.fromkeys(r["tool"] for r in rows):
            s = [r for r in rows if r["tool"] == t and
                 (r["group"] == g if flag is None else
                  r["group"].startswith("mp3") and int(r["tuned_on"]) == flag)]
            if s:
                a, b = sum(int(r["bytes"]) for r in s), sum(int(r["out_bytes"]) for r in s)
                print("%-20s %-18s %5d %12d %12d %7.2f%%" % (g, t, len(s), a, b, 100 - 100 * b / a))


def cmd_check(args):
    if args.path is None:
        raise SystemExit("check needs the CSV of an earlier run")
    with open(args.path, newline="") as f:
        old = {(r["sha256"], r["tool"]): r for r in csv.DictReader(f)}
    jobs = [(e, p, *t) for e, p in present(args.group) for t in tools(e)
            if t[0].startswith("pp") and (e["sha256"], t[0]) in old]
    bad = 0
    with ThreadPoolExecutor(args.jobs) as pool:
        for r in pool.map(measure, jobs):
            same = old[r["sha256"], r["tool"]]["out_sha256"] == r["out_sha256"]
            bad += not same
            print("%s  %-22s %s" % ("same     " if same else "DIFFERENT", r["tool"], r["name"]))
    print("%d archives compared, %d differ" % (len(jobs), bad))
    return 1 if bad or not jobs else 0


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("command", choices=["fetch", "run", "check"])
    ap.add_argument("path", nargs="?")
    ap.add_argument("-g", "--group")
    ap.add_argument("-j", "--jobs", type=int, default=os.cpu_count())
    args = ap.parse_args()
    return {"fetch": cmd_fetch, "run": cmd_run, "check": cmd_check}[args.command](args)


if __name__ == "__main__":
    sys.exit(main())
