#!/bin/sh
# test-heavy.sh — GB-scale round-trip with a peak-memory ceiling.
#
# The point of this test is NOT throughput. It is the streaming invariant:
# peak RSS must stay flat as the file grows. A regression that reads the whole
# file into RAM still passes every correctness test in test-roundtrip.sh, and
# only shows up here.
#
# Env: PP_HEAVY_GB (default 4), PP_RSS_LIMIT_MB (default 500), PP_TMP (default /tmp)
set -e

PP=./pp
GB=${PP_HEAVY_GB:-4}
LIMIT_MB=${PP_RSS_LIMIT_MB:-500}
TMP=${PP_TMP:-/tmp}
BIG="$TMP/pp-heavy-src.bin"
CMP="$TMP/pp-heavy.pp"
OUT="$TMP/pp-heavy.out"
SEED=bench/corpus/pv-power.f64

cleanup() { rm -f "$BIG" "$CMP" "$OUT" "$TMP/pp-heavy-seed.bin"; }
trap cleanup EXIT

[ -f "$SEED" ] || { echo "SKIP: run bench/gen_corpus.py first"; exit 0; }

# max RSS in MB for a command; portable between GNU time and BSD time
rss_mb() {
    if /usr/bin/time -l true 2>&1 | grep -q "maximum resident"; then
        /usr/bin/time -l "$@" 2>&1 >/dev/null | awk '/maximum resident/ {printf "%d", $1/1048576}'
    else
        /usr/bin/time -f %M "$@" 2>&1 >/dev/null | awk 'END {printf "%d", $1/1024}'
    fi
}

echo "building ${GB} GB test file from labelled telemetry corpus..."
# 8 MB seed -> 64 MB chunk -> repeat. Concatenated telemetry stays realistic
# (each 512 KB block is independent, so repetition does not inflate the ratio).
cat "$SEED" "$SEED" "$SEED" "$SEED" "$SEED" "$SEED" "$SEED" "$SEED" > "$TMP/pp-heavy-seed.bin"
: > "$BIG"
i=0
reps=$((GB * 16))
while [ $i -lt $reps ]; do
    cat "$TMP/pp-heavy-seed.bin" >> "$BIG"
    i=$((i + 1))
done
SRC_BYTES=$(wc -c < "$BIG" | tr -d ' ')
echo "  source: $SRC_BYTES bytes"

FAIL=0
for K in ts lz; do
    echo
    echo "--- codec $K"
    CRSS=$(rss_mb $PP c -q -k "$K" "$BIG" "$CMP")
    CBYTES=$(wc -c < "$CMP" | tr -d ' ')
    DRSS=$(rss_mb $PP d -q "$CMP" "$OUT")

    cmp -s "$BIG" "$OUT" || { echo "FAIL: $K round-trip mismatch at GB scale"; FAIL=1; continue; }

    RATIO=$(awk -v a="$SRC_BYTES" -v b="$CBYTES" 'BEGIN{printf "%.3f", a/b}')
    echo "  round-trip: bit-exact, CRC verified  (ratio ${RATIO}x)"
    echo "  peak RSS: compress ${CRSS} MB, decompress ${DRSS} MB (limit ${LIMIT_MB} MB)"

    [ "$CRSS" -le "$LIMIT_MB" ] || { echo "FAIL: compress RSS ${CRSS} MB over ${LIMIT_MB} MB"; FAIL=1; }
    [ "$DRSS" -le "$LIMIT_MB" ] || { echo "FAIL: decompress RSS ${DRSS} MB over ${LIMIT_MB} MB"; FAIL=1; }
done

echo
[ $FAIL -eq 0 ] && echo "HEAVY TEST PASSED (${GB} GB, RSS stayed under ${LIMIT_MB} MB)" && exit 0
echo "HEAVY TEST FAILED"; exit 1
