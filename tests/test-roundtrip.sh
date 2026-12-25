#!/bin/sh
# test-roundtrip.sh — bit-exact round-trip + edge cases for pied-piper.
# Run from the repo root (make test). Exits non-zero on first failure.
set -e

PP=${PP:-./pp}
TD="$(mktemp -d)"
trap 'rm -rf "$TD"' EXIT
PASS=0

check() { # check <name> <codec> <file>
    name="$1"; codec="$2"; f="$3"
    $PP c -q -k "$codec" "$f" "$TD/c.pp"
    $PP d -q "$TD/c.pp" "$TD/d.out"
    cmp -s "$f" "$TD/d.out" || { echo "FAIL: $name ($codec) round-trip mismatch"; exit 1; }
    PASS=$((PASS+1))
    echo "ok: $name ($codec)"
}

# --- corpus fixtures ---
: > "$TD/empty"

printf 'abc' > "$TD/tiny3"                      # 3 bytes: ts -> all tail
printf 'abcdefg' > "$TD/tiny7"                  # 7 bytes: ts -> all tail
printf 'abcdefgh' > "$TD/tiny8"                 # exactly one f64 sample

python3 - "$TD" <<'EOF'
import struct, sys, math, random
td = sys.argv[1]
# constant series (best case: 1 bit/sample after first)
open(td+"/const.f64","wb").write(struct.pack("<10000d", *([42.5]*10000)))
# NaN / Inf / -0.0 / denormal bit patterns
special = [float("nan"), float("inf"), float("-inf"), -0.0, 0.0, 5e-324, 1.7e308] * 300
open(td+"/special.f64","wb").write(struct.pack("<%dd" % len(special), *special))
# quantized sensor walk (realistic telemetry: 2 decimals)
random.seed(7)
v, out = 230.0, []
for _ in range(300000):
    v += random.gauss(0, 0.05)
    out.append(round(v, 2))
open(td+"/sensor.f64","wb").write(struct.pack("<%dd" % len(out), *out))
# full-precision noisy floats (worst case for XOR codec)
random.seed(8)
out = [random.random() for _ in range(100000)]
open(td+"/noise.f64","wb").write(struct.pack("<%dd" % len(out), *out))
# random bytes (lz raw-fallback path)
random.seed(9)
open(td+"/random.bin","wb").write(bytes(random.getrandbits(8) for _ in range(300000)))
# highly repetitive text (lz best case)
open(td+"/repeat.txt","wb").write(b"the quick brown fox jumps over the lazy dog. " * 20000)
# single distinct byte (huffman 1-symbol edge)
open(td+"/onesym.bin","wb").write(b"\x00" * 65536)
EOF

# --- ts codec ---
check "empty file"          ts "$TD/empty"
check "3-byte tail-only"    ts "$TD/tiny3"
check "7-byte tail-only"    ts "$TD/tiny7"
check "single sample"       ts "$TD/tiny8"
check "constant series"     ts "$TD/const.f64"
check "NaN/Inf/denormals"   ts "$TD/special.f64"
check "quantized sensor"    ts "$TD/sensor.f64"
check "full-noise floats"   ts "$TD/noise.f64"

# --- lz codec ---
check "empty file"          lz "$TD/empty"
check "tiny text"           lz "$TD/tiny7"
check "random bytes"        lz "$TD/random.bin"
check "repetitive text"     lz "$TD/repeat.txt"
check "one-symbol block"    lz "$TD/onesym.bin"
check "sensor data via lz"  lz "$TD/sensor.f64"

# --- ts codec: shapes real telemetry actually takes ---
python3 - "$TD" <<'EOF'
import struct, sys, random, math
td = sys.argv[1]
rng = random.Random(21)
# NaN gaps: a missing sample cannot be scaled to an integer
v, out = 230.0, []
for _ in range(60000):
    v += rng.gauss(0, 0.05)
    out.append(float("nan") if rng.random() < 0.05 else round(v, 2))
open(td+"/nan-gaps.f64","wb").write(struct.pack("<%dd" % len(out), *out))
# A sensor resting around zero, rounded: some readings are -0.0.
out = [round(rng.gauss(0, 0.05), 2) for _ in range(20000)]
assert any(str(v) == "-0.0" for v in out)
open(td+"/neg-zero.f64","wb").write(struct.pack("<%dd" % len(out), *out))
# every sample non-finite: the exception channel carries the whole block
out = [float("nan"), float("inf"), float("-inf")] * 5000
open(td+"/all-exc.f64","wb").write(struct.pack("<%dd" % len(out), *out))
# timestamp column beside a decimal column, interleaved
ts, v, out = 1_700_000_000_000_000, 400.0, []
for _ in range(30000):
    ts += 1_000_000
    v += rng.gauss(0, 0.05)
    out += [float(ts), round(v, 2)]
open(td+"/ts-micros.f64","wb").write(struct.pack("<%dd" % len(out), *out))
EOF
check "NaN gaps"            ts "$TD/nan-gaps.f64"
check "a few negative zeros" ts "$TD/neg-zero.f64"
check "all non-finite"      ts "$TD/all-exc.f64"
check "timestamp interleave" ts "$TD/ts-micros.f64"
# an outage: one step of eight hours in microseconds needs more than 32 raw bits
python3 - "$TD" <<'EOF'
import struct, sys
ts, out = 1_700_000_000_000_000, []
for i in range(3000):
    ts += 8 * 3600 * 1_000_000 if i % 700 == 0 else 1_000_000
    out.append(float(ts))
open(sys.argv[1]+"/outage.f64","wb").write(struct.pack("<%dd" % len(out), *out))
EOF
check "timestamp outage"    ts "$TD/outage.f64"

# --- vid codec: Y4M and headerless raw, every chroma layout ---
if command -v ffmpeg >/dev/null; then
    for FMT in yuv420p yuv422p yuv444p gray; do
        ffmpeg -loglevel error -y -f lavfi -i "testsrc2=size=64x48:rate=10" -t 0.4 \
            -pix_fmt $FMT "$TD/v-$FMT.y4m"
        $PP c -q -k vid "$TD/v-$FMT.y4m" "$TD/v.pp"
        $PP d -q "$TD/v.pp" "$TD/v.out"
        cmp -s "$TD/v-$FMT.y4m" "$TD/v.out" || { echo "FAIL: vid $FMT round-trip"; exit 1; }
        PASS=$((PASS+1)); echo "ok: vid $FMT (Y4M)"
    done
    # headerless raw planar, the shape sensors and capture cards dump
    ffmpeg -loglevel error -y -f lavfi -i "testsrc2=size=64x48:rate=10" -t 0.4 \
        -pix_fmt yuv420p -f rawvideo "$TD/raw.yuv"
    $PP c -q -g 64x48 "$TD/raw.yuv" "$TD/raw.pp"
    $PP d -q "$TD/raw.pp" "$TD/raw.out"
    cmp -s "$TD/raw.yuv" "$TD/raw.out" || { echo "FAIL: vid headerless raw round-trip"; exit 1; }
    PASS=$((PASS+1)); echo "ok: vid headerless raw (-g 64x48)"
    # a non-video file must be refused, not silently mangled
    if $PP c -q -k vid "$TD/repeat.txt" "$TD/bad.pp" 2>/dev/null; then
        echo "FAIL: vid accepted a non-Y4M file"; exit 1
    fi
    PASS=$((PASS+1)); echo "ok: vid refuses non-Y4M input"
else
    echo "skip: vid tests (ffmpeg not installed)"
fi

# --- determinism across thread counts (blocks are context-free) ---
$PP c -q -k ts -t 1 "$TD/sensor.f64" "$TD/t1.pp"
$PP c -q -k ts -t 8 "$TD/sensor.f64" "$TD/t8.pp"
cmp -s "$TD/t1.pp" "$TD/t8.pp" || { echo "FAIL: thread-count changed output"; exit 1; }
PASS=$((PASS+1)); echo "ok: determinism t=1 vs t=8"

# --- corruption never yields wrong output ---
# The invariant is not "every flipped bit is rejected" — a bit inside an unused
# Huffman code-length slot changes nothing, and accepting it is correct. What
# must never happen is a successful exit alongside a wrong file. Sweep many
# byte positions and hold every one of them to that rule.
$PP c -q -k lz "$TD/repeat.txt" "$TD/corrupt-src.pp"
SZ=$(wc -c < "$TD/corrupt-src.pp" | tr -d ' ')
BAD=0
POS=8
while [ "$POS" -lt "$SZ" ]; do
    python3 - "$TD" "$POS" <<'EOF'
import sys
td, pos = sys.argv[1], int(sys.argv[2])
d = bytearray(open(td+"/corrupt-src.pp","rb").read())
d[pos] ^= 0xFF
open(td+"/corrupt.pp","wb").write(d)
EOF
    if $PP d -q "$TD/corrupt.pp" "$TD/corrupt.out" 2>/dev/null; then
        cmp -s "$TD/repeat.txt" "$TD/corrupt.out" || {
            echo "FAIL: byte $POS corrupted -> exit 0 with WRONG output"; BAD=1; break; }
    fi
    POS=$((POS + 7))
done
[ $BAD -eq 0 ] || exit 1
PASS=$((PASS+1)); echo "ok: corruption never yields wrong output (swept $SZ bytes)"

# --- raw fallback never expands beyond bound ---
insz=$(wc -c < "$TD/random.bin")
$PP c -q -k lz "$TD/random.bin" "$TD/rand.pp"
outsz=$(wc -c < "$TD/rand.pp")
bound=$((insz + insz / 1048576 * 16 + 128))
[ "$outsz" -le "$bound" ] || { echo "FAIL: expansion $insz -> $outsz exceeds bound"; exit 1; }
PASS=$((PASS+1)); echo "ok: incompressible expansion bounded ($insz -> $outsz)"

echo "ALL $PASS TESTS PASSED"
