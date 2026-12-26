#!/bin/sh
# test-pack.sh — JPEG, zip, gzip and PNG taken apart and put back, whole and
# damaged, and video frames of awkward sizes. Run from the repo root (make test).
set -e

PP=${PP:-./pp}
TD="$(mktemp -d)"
trap 'rm -rf "$TD"' EXIT
PASS=0
ok()   { PASS=$((PASS+1)); echo "ok: $1"; }
fail() { echo "FAIL: $1"; exit 1; }
JOBS=$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 2)

mkdir "$TD/in" "$TD/small"
python3 tests/gen_packed.py "$TD/in"
python3 tests/gen_packed.py "$TD/small" small

# --- every file comes back, whatever its state ---
cat > "$TD/rt.sh" <<'EOF'
f=$2; b=$3/rt-$(basename "$f"); opt=$4
$1 c -q -t 1 --no-verify $opt "$f" "$b.pp" && $5 $1 d -q -t 1 "$b.pp" "$b.out" && cmp -s "$f" "$b.out" || { echo "$f"; exit 1; }
[ "$(wc -c < "$b.pp")" -le $(($(wc -c < "$f") + 64)) ] || { echo "$f grew"; exit 1; }
rm -f "$b.pp" "$b.out"
EOF
all() { # all <dir> <options> <before the command that restores>
    find "$1" -type f | sort | xargs -P "$JOBS" -I{} sh "$TD/rt.sh" "$PP" {} "$TD" "$2" "$3" || fail "round trip ($2)"
}
all "$TD/in" ""
ok "$(ls "$TD/in" | wc -l | tr -d ' ') files, codec chosen automatically"
all "$TD/small" "-k zip" "env PP_PLAIN=1"          # what AVX2 wrote, read without it
all "$TD/small" "-k jpg"
all "$TD/small" "-x -k lz"
ok "small files with -k zip, -k jpg and -x"

# --- known by content, and worth it ---
size() { $PP c -q "$@" "$TD/c.pp"; wc -c < "$TD/c.pp"; }
is() { # is <codec> <file> <at most this many percent of the original>
    $PP c "$TD/in/$2" "$TD/c.pp" 2>&1 | grep -q "codec=$1 .*verified" || fail "$2 not recognised as $1"
    [ $(($(wc -c < "$TD/c.pp") * 100)) -le $(($(wc -c < "$TD/in/$2") * $3)) ] || fail "$2: only $(wc -c < "$TD/c.pp") bytes"
}
is jpg j-420.jpg 72; is jpg j-prog.jpg 75; is jpg j-cmyk.jpg 76; is jpg j-422-restart.jpg 77
is zip z-level1.gz 65; is zip z-level9.gz 68; is zip z-document.docx 75; is zip z-picture.png 80
ok "recognised, and smaller"
head -c 8388608 /dev/zero > "$TD/pad"; cat "$TD/in/j-420.jpg" "$TD/pad" > "$TD/huge.jpg"
$PP c "$TD/huge.jpg" "$TD/c.pp" > "$TD/log" 2>&1; grep -q "codec=lz" "$TD/log" && grep -q "pp: -k jpg would" "$TD/log" || fail "large files are for the user to decide"
ok "a large JPEG takes the fast way, and says so"
# the same data inside a second archive is seen for what it is
[ "$(size "$TD/in/z-nested.zip")" -lt $(($(size "$TD/in/z-document.docx") * 110 / 100)) ] || fail "nested archives"
ok "archives inside archives"
cat "$TD/in/j-420.jpg" "$TD/in/j-prog.jpg" "$TD/in/j-444.jpg" > "$TD/three"
[ "$(size -b 1 -k jpg "$TD/three")" -lt $(($(wc -c < "$TD/three") * 72 / 100)) ] || fail "several images in one block"
ok "several images in one block"

# --- encoders that search for the cheapest way, office files, older archives ---
python3 - "$TD" <<'EOF'
import base64, io, sys, zipfile
z = zipfile.ZipFile(io.BytesIO(base64.b64decode(open("tests/office.b64").read())))
z.extractall(sys.argv[1] + "/office")
EOF
plain=$(size -k zip "$TD/office/zlib.zip")
for e in 7z5 7z9 libdeflate zopfli; do
    sh "$TD/rt.sh" "$PP" "$TD/office/$e.zip" "$TD" "-k zip" || fail "$e"
    [ "$(size -k zip "$TD/office/$e.zip")" -lt $((plain * 122 / 100)) ] || fail "$e: its choices cost too much"
done
ok "zip files by 7-Zip, libdeflate and Zopfli, foreseen"
$PP d -q "$TD/office/old.pp" "$TD/old.zip" && cmp -s "$TD/old.zip" "$TD/office/7z9.zip" || fail "archive of the older text model"
$PP d -q "$TD/office/old2.pp" "$TD/old.zip" && cmp -s "$TD/old.zip" "$TD/office/zopfli.zip" || fail "archive without jumps"
ok "archives from before the office dictionaries, and from before the jumps"

# --- screenshots are mostly nothing, and unfold to hundreds of times their size ---
python3 - "$TD" <<'EOF'
import random, struct, sys, zipfile, zlib
r = random.Random(4)
def png(w, h, marks):
    rows = [bytearray(1 + 3 * w) for _ in range(h)]
    for _ in range(marks):
        x, y, c = r.randrange(w - 40), r.randrange(h - 12), r.randbytes(3)
        for k in range(12):
            rows[y + k][1 + 3 * x:1 + 3 * x + 120] = c * 40
    def chunk(t, d):
        return struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d))
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0))
            + chunk(b"IDAT", zlib.compress(b"".join(rows), 9)) + chunk(b"IEND", b""))
with zipfile.ZipFile(sys.argv[1] + "/shots.zip", "w", zipfile.ZIP_DEFLATED) as z:
    for i in range(2):
        z.writestr(zipfile.ZipInfo("shot%d.png" % i), png(1600, 900 + i, 60))
EOF
sh "$TD/rt.sh" "$PP" "$TD/shots.zip" "$TD" "-k zip" || fail "screenshots"
[ $(($(size -k zip "$TD/shots.zip") * 4)) -lt "$(wc -c < "$TD/shots.zip")" ] || fail "screenshots were not opened"
ok "screenshots, unfolded all the way"

${CC:-cc} -O2 -std=c99 -Wall -Wextra ${SEGS_FLAGS} -o "$TD/segs" tests/segs.c src/codec_cm.c src/cm.c -lm
MALLOC_PERTURB_=77 "$TD/segs" || fail "parts of text with long repeats"
ok "parts of text with long repeats"

# --- a damaged archive never comes back as a wrong file ---
python3 - "$PP" "$TD" <<'EOF' || fail "damage accepted"
import os, random, subprocess, sys
from concurrent.futures import ThreadPoolExecutor
pp, td = sys.argv[1:]
r = random.Random(9)
jobs = []
for name in ("../office/7z9.zip", "../office/zopfli.zip", "j-420.jpg", "j-prog.jpg", "z-document.docx", "z-picture.png", "z-level9.gz", "z-fixed.zz"):
    arc, orig = td + "/x.pp", open(td + "/small/" + name, "rb").read()
    subprocess.run([pp, "c", "-q", "-k", "zip", td + "/small/" + name, arc], check=True)
    good = open(arc, "rb").read()
    for i in range(40):
        d = bytearray(good)
        d[r.randrange(36, 60) if i % 3 == 0 and len(d) > 60 else r.randrange(len(d))] ^= 1 << r.randrange(8)
        jobs.append((len(jobs), name, bytes(d), orig))


def attempt(job):
    n, name, d, orig = job
    src, dst = "%s/y%d.pp" % (td, n), "%s/y%d.out" % (td, n)
    open(src, "wb").write(d)
    rc = subprocess.run([pp, "d", "-q", "-t", "1", src, dst], capture_output=True).returncode
    if rc not in (0, 1):
        return "%s: exit %d" % (name, rc)
    if rc == 0 and open(dst, "rb").read() != orig:
        return "%s: wrong output" % name
    return rc


with ThreadPoolExecutor(os.cpu_count()) as pool:
    results = list(pool.map(attempt, jobs))
for x in results:
    if isinstance(x, str):
        sys.exit(x)
print("   %d of %d damaged archives refused, the rest restored exactly" % (sum(results), len(jobs)))
EOF
ok "damage never yields wrong output"

# --- video frames larger than the usual block limit, and larger than storable ---
# one frame of 72 MB, as 4K makes blocks of 99: past the 64 MB of other codecs
python3 - > "$TD/big" <<'EOF'
import random, sys
r = random.Random(2)
row = bytes((x * x // 97 & 31) + r.randrange(4) for x in range(9000))
sys.stdout.buffer.write(b"".join(row[y % 7:] + row[:y % 7] for y in range(8000)))
EOF
$PP c -q --no-verify -g 9000x8000:mono "$TD/big" "$TD/c.pp" || fail "large frame: compress"
$PP v -q "$TD/c.pp" "$TD/big" || fail "large frame: cannot be read back"
ok "video blocks over 64 MB"
python3 tests/gen_video.py 4k > "$TD/4k"
$PP c -q --no-verify -g 3840x2160 "$TD/4k" "$TD/c.pp" || fail "4K: compress"
$PP d -q "$TD/c.pp" "$TD/4k.out"                     || fail "4K: cannot be read back"
cmp -s "$TD/4k" "$TD/4k.out"                         || fail "4K: comes back different"
rm -f "$TD/4k" "$TD/4k.out"
ok "4K video, 9 frames"
head -c 70000 "$TD/big" > "$TD/line"
! $PP c -q -g 70000x1:mono "$TD/line" "$TD/c.pp" 2>/dev/null || fail "a width that does not fit its field"
ok "frames too wide for the format are refused"

echo "ALL $PASS PACK TESTS PASSED"
