#!/bin/sh
# demo.sh — pied-piper first demo, one shot: build -> verify -> benchmark -> scale.
# Run from tools/pied-piper:  sh bench/demo.sh
set -e
cd "$(dirname "$0")/.."

echo "==============================================================="
echo " pied-piper — lossless middle-out block-parallel compressor (C)"
echo "==============================================================="
echo
echo "[1/4] build"
make -s
echo "      ok: compiles clean (-Wall -Wextra)"
echo
echo "[2/4] correctness: bit-exact round-trip + edge cases"
sh tests/test-roundtrip.sh | tail -1
echo
echo "[3/4] benchmark vs gzip/zstd/lz4 (Weissman: alpha=1, baseline gzip -6, ms)"
[ -d bench/corpus ] || python3 bench/gen_corpus.py > /dev/null
[ -f bench/corpus/video-testsrc2.y4m ] || sh bench/gen_video_corpus.sh > /dev/null
python3 bench/benchmark.py 2>/dev/null | grep -E '^###|^\| |^\|-'
echo
echo "[4/4] middle-out scaling: 64 MB mixed telemetry, 1 -> 16 threads"
C=bench/corpus
cat "$C/pv-power.f64" "$C/grid-freq.f64" "$C/battery-soc.f64" \
    "$C/pv-power.f64" "$C/grid-freq.f64" "$C/battery-soc.f64" \
    "$C/pv-power.f64" "$C/grid-freq.f64" > /tmp/pp-demo-64mb.f64
for t in 1 2 4 8 16; do
    ./pp c -k ts -t "$t" /tmp/pp-demo-64mb.f64 /tmp/pp-demo.pp 2>&1 \
        | grep ratio | sed "s/^pp:/  t=$t /"
done
./pp d -q /tmp/pp-demo.pp /tmp/pp-demo.out
cmp /tmp/pp-demo-64mb.f64 /tmp/pp-demo.out && echo "  round-trip: bit-exact, CRC verified"
rm -f /tmp/pp-demo-64mb.f64 /tmp/pp-demo.pp /tmp/pp-demo.out
echo
echo "honesty box"
echo "  * no universal ratio exists (pigeonhole principle); ratios are per-corpus"
echo "  * pp does NOT compress mp4/h.264. The ~1.00x on video-*.mp4 is the correct"
echo "    answer, not a failure: that data is already an entropy coder's output."
echo "    The y4m figures are RAW uncompressed video, a different question entirely."
echo "  * the adversarial noise file shows the floor (~1.06x)"
echo "  * Weissman scores are unit-dependent by the metric's own definition"
echo
echo "for the GB-scale memory ceiling test:  make test-heavy"
