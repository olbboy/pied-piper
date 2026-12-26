#!/usr/bin/env python3
"""bench-office.py — pp -k zip on real docx, xlsx and pptx files.

    python3 bench/bench-office.py [-s hold] [-j N] [-o out.csv] [name...]

Fetches the archive named in office-corpus.json once, checks every file by
SHA-256, compresses it with pp, xz and zstd (where installed), restores what pp
made and compares. One row a file."""
import argparse
import csv
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import tarfile
import tempfile
import time
import urllib.request
from concurrent.futures import ThreadPoolExecutor

HERE = os.path.dirname(os.path.abspath(__file__))
SPEC = json.load(open(os.path.join(HERE, "office-corpus.json")))
KEEP = os.path.join(HERE, "corpus", "office")
FIELDS = ("set", "name", "bytes", "tool", "out_bytes", "comp_s", "decomp_s")


def sha(data):
    return hashlib.sha256(data).hexdigest()


def fetch(files):
    os.makedirs(KEEP, exist_ok=True)
    want = {f["path"]: f for f in files if not os.path.exists(os.path.join(KEEP, f["sha256"]))}
    if not want:
        return
    tgz = os.path.join(KEEP, "source.tgz")
    if not os.path.exists(tgz):
        print("fetching", SPEC["archive"]["url"], file=sys.stderr)
        with urllib.request.urlopen(SPEC["archive"]["url"], timeout=300) as r, open(tgz + ".part", "wb") as out:
            shutil.copyfileobj(r, out)
        os.replace(tgz + ".part", tgz)
    if sha(open(tgz, "rb").read()) != SPEC["archive"]["sha256"]:
        os.remove(tgz)
        sys.exit("the archive is not the one these files came from")
    with tarfile.open(tgz) as t:
        for m in t:
            f = want.get(m.name.split("/", 1)[-1])
            if f and m.isfile():
                data = t.extractfile(m).read()
                if sha(data) != f["sha256"]:
                    sys.exit(f["path"] + ": not the file that was measured")
                open(os.path.join(KEEP, f["sha256"]), "wb").write(data)


def timed(cmd, out=None):
    t = time.time()
    subprocess.run(cmd, check=True, stdout=out, stderr=subprocess.DEVNULL)
    return round(time.time() - t, 2)


def measure(pp, f):
    src, rows = os.path.join(KEEP, f["sha256"]), []
    with tempfile.TemporaryDirectory() as td:
        arc, back = td + "/a", td + "/b"
        c = timed([pp, "c", "-q", "-t", "1", "--no-verify", "-k", "zip", src, arc])
        d = timed([pp, "d", "-q", "-t", "1", arc, back])
        if sha(open(back, "rb").read()) != f["sha256"]:
            sys.exit(f["name"] + ": came back different")
        rows.append(("pp -k zip", os.path.getsize(arc), c, d))
        for tool, cmd in (("xz -9e", ["xz", "-9e", "-c", src]), ("zstd -19 --ultra", ["zstd", "-19", "--ultra", "-c", src])):
            if shutil.which(cmd[0]):
                with open(arc, "wb") as out:
                    c = timed(cmd, out)
                rows.append((tool, os.path.getsize(arc), c, ""))
    return [(f["set"], f["name"], f["bytes"]) + r for r in rows]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("-s", "--set", default="hold", choices=("hold", "tune", "all"))
    ap.add_argument("-j", "--jobs", type=int, default=1, help="files at a time; more makes the times less reliable")
    ap.add_argument("-o", "--out", default="-")
    ap.add_argument("--pp", default="./pp")
    ap.add_argument("name", nargs="*", help="only files whose name matches")
    a = ap.parse_args()
    files = [f for f in SPEC["files"] if a.set in ("all", f["set"])
             and (not a.name or any(re.search(n, f["name"]) for n in a.name))]
    fetch(files)
    out = csv.writer(sys.stdout if a.out == "-" else open(a.out, "w", newline=""), lineterminator="\n")
    out.writerow(FIELDS)
    total = {}
    with ThreadPoolExecutor(a.jobs) as pool:
        for rows in pool.map(lambda f: measure(a.pp, f), sorted(files, key=lambda f: f["bytes"])):
            for r in rows:
                out.writerow(r)
                n, m = total.get(r[3], (0, 0))
                total[r[3]] = (n + r[2], m + r[4])
    for tool, (n, m) in total.items():
        print("%-18s %11d -> %11d  %.2f%% smaller" % (tool, n, m, 100 * (1 - m / n)), file=sys.stderr)


if __name__ == "__main__":
    main()
