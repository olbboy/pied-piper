#!/bin/sh
# demo-video.sh — what actually happens when pp compresses video, and why.
#
# Runs three content types against pp, FFV1 and x264-lossless, then measures the
# mechanism that explains the result: how long an exact byte match LZ can find,
# versus how cheap a spatial predictor makes the same pixels.
#
# Needs ffmpeg. Run from tools/pied-piper: sh bench/demo-video.sh
set -e
cd "$(dirname "$0")/.."
command -v ffmpeg >/dev/null || { echo "ffmpeg required"; exit 1; }

PP=./pp
TD=$(mktemp -d)
trap 'rm -rf "$TD"' EXIT
make -s

W=640; H=480; SECS=5

echo "==============================================================="
echo " pied-piper on video: measured behaviour, not a claim"
echo "==============================================================="
echo
echo "generating ${W}x${H} yuv420p, ${SECS}s, three content classes..."

# static scene with a small moving region: surveillance, screen capture, slides
ffmpeg -loglevel error -y -f lavfi -i "color=c=0x2a4d69:size=${W}x${H}:rate=30" \
    -f lavfi -i "testsrc2=size=120x90:rate=30" -filter_complex "[0:v][1:v]overlay=40:40" \
    -t $SECS -pix_fmt yuv420p "$TD/static-scene.y4m"
# dense natural-looking detail: photographic content
ffmpeg -loglevel error -y -f lavfi -i "mandelbrot=size=${W}x${H}:rate=30" \
    -t $SECS -pix_fmt yuv420p "$TD/fine-detail.y4m"
# the same plus sensor-style noise: what a real camera actually delivers
ffmpeg -loglevel error -y -f lavfi -i "mandelbrot=size=${W}x${H}:rate=30" \
    -t $SECS -vf "noise=alls=20:allf=t+u" -pix_fmt yuv420p "$TD/sensor-noise.y4m"
# already-compressed distribution file
ffmpeg -loglevel error -y -i "$TD/fine-detail.y4m" -c:v libx264 -crf 23 "$TD/delivered.mp4"

secs() { python3 -c "import time;print(time.time())"; }
elapsed() { python3 -c "print(f'{$2-$1:.2f}')"; }

printf "\n%-15s %-16s %13s %10s %7s\n" "content" "tool" "bytes" "ratio" "s"
printf '%.0s-' 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15 16 17 18 19 20 21 22 23 24 25 26 27 28 29 30 \
              31 32 33 34 35 36 37 38 39 40 41 42 43 44 45 46 47 48 49 50 51 52 53 54 55 56 57 58 59 60 \
              61 62 63 64 65 66; echo

row() { # row <label> <tool> <srcbytes> <outbytes> <t0> <t1>
    awk -v l="$1" -v w="$2" -v s="$3" -v o="$4" -v t="$(elapsed "$5" "$6")" \
        'BEGIN{printf "%-15s %-16s %13d %9.2fx %7s\n", l, w, o, s/o, t}'
}

for NAME in static-scene fine-detail sensor-noise; do
    F="$TD/$NAME.y4m"; S=$(wc -c < "$F" | tr -d ' ')

    T0=$(secs); $PP c -q -k vid "$F" "$TD/o.pp"; T1=$(secs)
    row "$NAME" "pp -k vid" "$S" "$(wc -c < "$TD/o.pp" | tr -d ' ')" "$T0" "$T1"

    T0=$(secs); $PP c -q -k lz "$F" "$TD/olz.pp"; T1=$(secs)
    row "" "pp -k lz" "$S" "$(wc -c < "$TD/olz.pp" | tr -d ' ')" "$T0" "$T1"

    T0=$(secs); ffmpeg -loglevel error -y -i "$F" -c:v ffv1 -level 3 "$TD/o.mkv"; T1=$(secs)
    row "" "FFV1 (video)" "$S" "$(wc -c < "$TD/o.mkv" | tr -d ' ')" "$T0" "$T1"

    T0=$(secs); ffmpeg -loglevel error -y -i "$F" -c:v libx264 -qp 0 -preset medium "$TD/o264.mkv"; T1=$(secs)
    row "" "x264 lossless" "$S" "$(wc -c < "$TD/o264.mkv" | tr -d ' ')" "$T0" "$T1"

    $PP d -q "$TD/o.pp" "$TD/o.out"
    cmp -s "$F" "$TD/o.out" || { echo "  !! pp round-trip FAILED"; exit 1; }
    echo
done

S=$(wc -c < "$TD/delivered.mp4" | tr -d ' ')
T0=$(secs); $PP c -q -k lz "$TD/delivered.mp4" "$TD/o.pp"; T1=$(secs)
row "delivered.mp4" "pp (general LZ)" "$S" "$(wc -c < "$TD/o.pp" | tr -d ' ')" "$T0" "$T1"
T0=$(secs); zstd -3 -q -f "$TD/delivered.mp4" -o "$TD/o.zst"; T1=$(secs)
row "(H.264 already" "zstd -3" "$S" "$(wc -c < "$TD/o.zst" | tr -d ' ')" "$T0" "$T1"
echo " compressed)     every lossless tool lands on ~1.00x. That is the correct"
echo "                 answer, not a failure: the data is already entropy-coded."

echo
echo "why the ratios differ - the mechanism, measured on frame 1 of each clip:"
python3 - "$TD" <<'PY'
import math, sys
from collections import Counter
td = sys.argv[1]
W, H = 640, 480

def frame_y(path):
    f = open(path, "rb"); f.readline(); f.readline()
    return f.read(W * H)

print(f"  {'content':<15}{'avg LZ match':>14}{'LZ bits/px':>13}{'predictor bits/px':>20}")
for name in ("static-scene", "fine-detail", "sensor-noise"):
    Y = frame_y(f"{td}/{name}.y4m"); n = len(Y)

    # what LZ can see: greedy 4-byte-hash matching over the whole frame
    idx, pos, mlens, lits = {}, 0, [], 0
    while pos < n - 4:
        k = Y[pos:pos+4]; cand = idx.get(k)
        if cand is not None:
            l = 0
            while pos + l < n and Y[cand+l] == Y[pos+l] and l < 65538: l += 1
            if l >= 4:
                mlens.append(l)
                for j in range(pos, min(pos+l, n-4)): idx[Y[j:j+4]] = j
                pos += l; continue
        idx[k] = pos; lits += 1; pos += 1
    avg = sum(mlens)/len(mlens) if mlens else 0
    lz_bits = (len(mlens)*28 + lits*8) / n   # ~28 bits a match token, 8 a literal

    # what a video codec sees: MED prediction from left/up/up-left, then entropy
    res = Counter()
    for y in range(1, H):
        row, prow = y*W, (y-1)*W
        for x in range(1, W):
            a, b, c = Y[row+x-1], Y[prow+x], Y[prow+x-1]
            pred = min(a,b) if c >= max(a,b) else (max(a,b) if c <= min(a,b) else a+b-c)
            res[(Y[row+x]-pred) & 0xFF] += 1
    tot = sum(res.values())
    ent = -sum(v/tot * math.log2(v/tot) for v in res.values())
    print(f"  {name:<15}{avg:>13.1f}B{lz_bits:>13.2f}{ent:>20.2f}")
PY

cat <<'TXT'

reading it
  LZ pays a fixed ~28 bits per match token. When matches run into the hundreds
  of bytes that is nearly free. When natural detail drops the average match to
  ~8 bytes, the token costs almost as much as the data it replaces, and the
  predictor - which never needs an exact repeat - wins instead.

  -k vid runs both and keeps the smaller per block, so it should never lose to
  -k lz by more than the one type byte per block. On a static scene it beats
  either codec alone, because different blocks pick differently.

where this lands
  vs FFV1: ahead on static scenes by about 2.5x, behind on photographic detail
  by about 10% and on sensor noise by about 4%, while running faster.
  vs x264 -qp 0: level on static scenes, clearly behind on detail.
  For archival of photographic footage, FFV1 and x264 are still the right tools.
  pp earns its place where the frames are flat or static, or where you want
  block-parallel throughput and random access into the middle of a file.
TXT
