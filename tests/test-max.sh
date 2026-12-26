#!/bin/sh
# test-max.sh — version 3 archives: -x, mp3, automatic choice, pp t and pp v.
# Run from the repo root (make test). Exits non-zero on first failure.
set -e

PP=${PP:-./pp}
TD="$(mktemp -d)"
trap 'rm -rf "$TD"' EXIT
PASS=0
ok()   { PASS=$((PASS+1)); echo "ok: $1"; }
fail() { echo "FAIL: $1"; exit 1; }

python3 tests/gen_fixtures.py "$TD"
: > "$TD/empty"; printf 'abc' > "$TD/tiny3"; printf 'abcdefgh' > "$TD/tiny8"

rt() { # rt <name> <file> <pp c options...>
    name="$1"; f="$2"; shift 2
    $PP c -q --no-verify "$@" "$f" "$TD/c.pp"  || fail "$name: compress"
    $PP d -q "$TD/c.pp" "$TD/d.out"            || fail "$name: decompress"
    cmp -s "$f" "$TD/d.out"                    || fail "$name: round-trip mismatch"
    PP_PLAIN=1 $PP d -q "$TD/c.pp" "$TD/d.out" && cmp -s "$f" "$TD/d.out" || fail "$name: not the same without AVX2"
    in=$(wc -c < "$f"); out=$(wc -c < "$TD/c.pp")
    [ "$out" -le $((in + 64)) ]                || fail "$name: expanded $in -> $out"
    ok "$name ($((in)) -> $((out)))"
}

for F in empty tiny3 tiny8 text.txt records.bin random.bin zeros.bin walk.f64; do
    rt "max bytes, $F" "$TD/$F" -x -k lz
done
for F in empty tiny3 tiny8 walk.f64 rows.f64 gaps.f64 special.f64 negzero.f64 huge.f64 outage.f64 jumps.f64 full.f64 tail5.f64; do
    rt "plain ts, $F" "$TD/$F" -k ts
    rt "max ts, $F" "$TD/$F" -x -k ts
done
rt "max vid, y4m"           "$TD/clip.y4m"       -x -k vid
rt "max vid, headerless"    "$TD/clip-70x45.yuv" -x -g 70x45
rt "max vid, luma as mono"  "$TD/clip-70x45.yuv" -x -g 70x1:mono

# --- clips that once took the video codecs out of bounds. The hashes are those of
# the archives made before that was fixed, which have to stay readable ---
vidhash() { # vidhash <clip> <geometry> <pp c options> <sha256 of the archive>
    python3 tests/gen_video.py "$1" > "$TD/v-$1"
    rt "clip $1${3:+, $3}" "$TD/v-$1" -t 1 -g "$2" $3
    [ "$(sha256sum < "$TD/c.pp" | cut -c1-64)" = "$4" ] || fail "clip $1 $3: the archive has changed"
}
vidhash loud 48x32 "-x" e1b7179aa87b7247aa6d4d2762e312e97bf0ee7d4af696859337f29d0192e227
vidhash loud 48x32 ""   35ffd3d6d7e22c872144d65c848fe624bdc810e82e53a30dc33df95ab20da5f6
vidhash pan  64x48 "-x" 4720e77475e371e3c5c0192896c3c6f98672ee07910ea42dd44ffea5fd4c40c9
vidhash pan  64x48 ""   014b18e9575d36c9f20b0c2b5997d54443d363c803b9754e6682907a6fd14d61

# --- archives the fuzzers broke a decoder with (make test-san sees more here) ---
for F in tests/fuzz/found/*.pp; do
    rc=0; $PP d -q "$F" "$TD/d.out" 2>/dev/null || rc=$?
    [ "$rc" = 1 ] || fail "$(basename "$F"): exit $rc instead of a refusal"
done
ok "archives once found by fuzzing are refused"

rt "mp3 codec on text"      "$TD/text.txt"       -k mp3
rt "mp3 codec on random"    "$TD/random.bin"     -k mp3

# --- MP3, every layout an encoder is likely to produce, then damage ---
if command -v ffmpeg >/dev/null && ffmpeg -loglevel quiet -encoders | grep -q libmp3lame; then
    SRC="sine=f=330:d=2.5[a];anoisesrc=d=2.5:a=0.08:seed=3[b];[a][b]amix=inputs=2"
    enc() { ffmpeg -loglevel error -y -f lavfi -i "$SRC" "$@" </dev/null; }
    enc -ac 2 -ar 44100 -c:a libmp3lame -b:a 128k                 "$TD/a-cbr128.mp3"
    enc -ac 2 -ar 48000 -c:a libmp3lame -q:a 2                    "$TD/a-vbr48k.mp3"
    enc -ac 1 -ar 32000 -c:a libmp3lame -b:a 64k                  "$TD/a-mono32k.mp3"
    enc -ac 2 -ar 44100 -c:a libmp3lame -b:a 192k -joint_stereo 0 "$TD/a-stereo.mp3"
    enc -ac 2 -ar 44100 -c:a libmp3lame -b:a 160k -reservoir 0    "$TD/a-nores.mp3"
    enc -ac 2 -ar 22050 -c:a libmp3lame -b:a 56k                  "$TD/a-mpeg2.mp3"
    enc -ac 1 -ar 11025 -c:a libmp3lame -b:a 24k                  "$TD/a-mpeg25.mp3"
    for F in "$TD"/a-*.mp3; do rt "mp3, $(basename "$F")" "$F" -k mp3; done
    python3 - "$TD" <<'EOF'
import random, sys
td = sys.argv[1]
r = random.Random(5)
a = open(td + "/a-cbr128.mp3", "rb").read()
b = open(td + "/a-mpeg2.mp3", "rb").read()
w = lambda n, d: open(td + "/" + n, "wb").write(d)
w("b-headcut.mp3", a[777:])
w("b-tailcut.mp3", a[:-333])
w("b-joined.mp3", a + b + a)
w("b-garbage.mp3", a[:9000] + r.randbytes(3000) + a[9000:])
d = bytearray(a)
for _ in range(60):
    d[r.randrange(len(d))] ^= 1 << r.randrange(8)
w("b-bitflips.mp3", bytes(d))
w("b-tagged.mp3", b"ID3\x04\0\0\0\0\x7f\x7f" + r.randbytes(16383) + a + b"TAG" + bytes(125))
EOF
    for F in "$TD"/b-*.mp3; do rt "mp3, $(basename "$F")" "$F" -k mp3; done
    # the codec has to earn its keep, not merely survive
    $PP c -q -k mp3 "$TD/a-cbr128.mp3" "$TD/c.pp"; $PP c -q -k lz "$TD/a-cbr128.mp3" "$TD/l.pp"
    [ "$(wc -c < "$TD/c.pp")" -lt "$(wc -c < "$TD/l.pp")" ] || fail "mp3 codec no smaller than lz"
    ok "mp3 codec beats lz on MP3"
    $PP c "$TD/a-cbr128.mp3" "$TD/c.pp" 2>&1 | grep -q 'codec=mp3.*verified' || fail "MP3 not recognised"
    cp "$TD/a-cbr128.mp3" "$TD/noext"
    $PP c "$TD/noext" "$TD/c.pp" 2>&1 | grep -q 'codec=mp3' || fail "MP3 without a name not recognised"
    $PP c "$TD/b-headcut.mp3" "$TD/c.pp" 2>&1 | grep -q 'codec=mp3' || fail "MP3 cut at the front not recognised"
    ok "MP3 recognised by content"
fi

# --- automatic choice ---
$PP c "$TD/clip.y4m" "$TD/c.pp" 2>&1 | grep -q 'codec=vid' || fail "Y4M not recognised"
$PP c "$TD/walk.f64" "$TD/c.pp" 2>&1 | grep -q 'codec=ts'  || fail ".f64 not recognised"
$PP c "$TD/text.txt" "$TD/c.pp" 2>&1 | grep -q 'codec=lz'  || fail "text should be lz"
{ cat "$TD/clip.y4m"; printf 'x'; } > "$TD/odd.y4m"         # not a whole number of frames
$PP c "$TD/odd.y4m" "$TD/c.pp" 2>&1 | grep -q 'codec=lz'   || fail "odd Y4M should fall back to lz"
ok "codec chosen automatically"

# --- plain mode still writes version 2, -x writes version 3 ---
ver() { od -An -tu1 -j4 -N1 "$1" | tr -d ' '; }
$PP c -q -k lz "$TD/text.txt" "$TD/v2.pp"; $PP c -q -x -k lz "$TD/text.txt" "$TD/v3.pp"
[ "$(ver "$TD/v2.pp")" = 2 ] && [ "$(ver "$TD/v3.pp")" = 3 ] || fail "container versions"
ok "container version 2 without -x, 3 with"

# --- the output depends on the input, not on the thread count ---
cat "$TD/text.txt" "$TD/records.bin" "$TD/text.txt" "$TD/random.bin" > "$TD/multi"
while [ "$(wc -c < "$TD/multi")" -lt 2200000 ]; do cat "$TD/multi" "$TD/multi" > "$TD/m2"; mv "$TD/m2" "$TD/multi"; done
$PP c -q -x -b 1 -t 1 --no-verify "$TD/multi" "$TD/t1.pp" & P1=$!
$PP c -q -x -b 1 -t 4 --no-verify "$TD/multi" "$TD/t4.pp" & P2=$!
wait $P1; wait $P2
cmp -s "$TD/t1.pp" "$TD/t4.pp" || fail "output depends on threads"
$PP v -q -t 3 "$TD/t4.pp" "$TD/multi" || fail "multi-block verify"
ok "same bytes from 1 and 4 threads"

# --- pp t and pp v tell good from bad, and leave nothing behind ---
$PP t -q "$TD/v3.pp" && $PP t -q "$TD/v2.pp" || fail "pp t on good archives"
$PP v -q "$TD/v3.pp" "$TD/text.txt" || fail "pp v on the original"
! $PP v -q "$TD/v3.pp" "$TD/random.bin" 2>/dev/null || fail "pp v accepted another file"
{ cat "$TD/text.txt"; printf 'x'; } > "$TD/longer"
! $PP v -q "$TD/v3.pp" "$TD/longer" 2>/dev/null || fail "pp v accepted a longer file"
head -c 5000 "$TD/text.txt" > "$TD/shorter"
! $PP v -q "$TD/v3.pp" "$TD/shorter" 2>/dev/null || fail "pp v accepted a shorter file"
{ cat "$TD/v3.pp"; printf 'x'; } > "$TD/extra.pp"
! $PP t -q "$TD/extra.pp" 2>/dev/null || fail "pp t accepted trailing bytes"
ok "pp t and pp v"
cp "$TD/text.txt" "$TD/self"
! $PP c -q "$TD/self" "$TD/self" 2>/dev/null && cmp -s "$TD/self" "$TD/text.txt" || fail "in-place compress destroyed the input"
! $PP d -q "$TD/v2.pp" "$TD/v2.pp" 2>/dev/null && $PP t -q "$TD/v2.pp" || fail "in-place decompress destroyed the archive"
ok "input and output may not be the same file"

# --- a damaged archive never comes back as a wrong file ---
python3 - "$PP" "$TD" <<'EOF' || fail "damage accepted"
import os, random, subprocess, sys
from concurrent.futures import ThreadPoolExecutor
pp, td = sys.argv[1:]
r = random.Random(3)
cases = [("walk.f64", ["-k", "ts"]), ("clip.y4m", ["-k", "vid"]), ("records.bin", ["-k", "lz"])]
if os.path.exists(td + "/a-mono32k.mp3"):
    cases.append(("a-mono32k.mp3", ["-k", "mp3"]))
jobs = []
for name, opt in cases:
    arc = td + "/x.pp"
    subprocess.run([pp, "c", "-q", "-x", *opt, td + "/" + name, arc], check=True)
    good, orig = open(arc, "rb").read(), open(td + "/" + name, "rb").read()
    for i in range(40):
        d = bytearray(good)
        at = i if i < 36 and i % 3 != 2 else r.randrange(len(d))
        d[at] ^= 1 << r.randrange(8)
        jobs.append((len(jobs), name, at, bytes(d), orig))


def attempt(job):
    n, name, at, d, orig = job
    src, dst = "%s/y%d.pp" % (td, n), "%s/y%d.out" % (td, n)
    open(src, "wb").write(d)
    rc = subprocess.run([pp, "d", "-q", src, dst], capture_output=True).returncode
    if rc not in (0, 1):
        return "%s: byte %d: exit %d" % (name, at, rc)
    if rc == 0 and open(dst, "rb").read() != orig:
        return "%s: byte %d: wrong output" % (name, at)
    return rc


with ThreadPoolExecutor(os.cpu_count()) as pool:
    results = list(pool.map(attempt, jobs))
for x in results:
    if isinstance(x, str):
        sys.exit(x)
bad = sum(results)
print("   %d of %d damaged archives refused, the rest restored exactly" % (bad, len(jobs)))
EOF
ok "damage never yields wrong output"

echo "ALL $PASS MAX TESTS PASSED"
