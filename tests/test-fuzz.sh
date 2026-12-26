#!/bin/sh
# test-fuzz.sh — runs fuzz-decode over one input per method (make test-fuzz).
set -e
ROUNDS=${1:-60}
TD="$(mktemp -d)"
trap 'rm -rf "$TD"' EXIT
python3 tests/gen_fixtures.py "$TD"
head -c 20000 "$TD/text.txt" > "$TD/t"; head -c 24000 "$TD/rows.f64" > "$TD/r"
head -c 24000 "$TD/gaps.f64" > "$TD/g"; head -c 24000 "$TD/huge.f64" > "$TD/h"
head -c 19000 "$TD/clip-70x45.yuv" > "$TD/v"
pids=""
run() { ./fuzz-decode "$ROUNDS" "$@" & pids="$pids $!"; }
run lz "$TD/t" ts "$TD/r" mixed "$TD/r"
mkdir "$TD/csv"; python3 tests/gen_csv.py "$TD/csv" small; C="$TD/csv"
run lz "$C/tidy.csv" lz "$C/ragged.csv" lz "$C/products.csv"
run lz "$C/odd-numbers.csv" lz "$C/odd-times.csv" lz "$C/wide.csv"
run ts "$TD/g" ts "$TD/h"
mkdir "$TD/ts"; python3 tests/gen_ts.py "$TD/ts" small; C="$TD/ts"
run ts1 "$C/step-600.f64" ts1 "$C/step-rounded.f64" ts1 "$C/few-levels.f64" ts1 "$C/float32.f64" ts1 "$C/holes.f64" \
    ts1 "$C/rows-with-holes.f64" ts1 "$C/bad-values.f64" ts1 "$C/one-same.f64" ts1 "$C/noise.f64" ts1 "$C/decimals.f64"
run 70x45 "$TD/v"
python3 tests/gen_video.py loud > "$TD/loud"; run 48x32 "$TD/loud"
run ts1 "$C/table-7.f64" ts1 "$C/table-300.f64" ts "$C/table-7.f64"
run ts1 "$C/related.f64" ts "$C/related.f64" ts "$C/echo.f64"
mkdir "$TD/small"; python3 tests/gen_packed.py "$TD/small" small; P="$TD/small"
run zip "$P/j-420.jpg" zip "$P/j-prog-restart.jpg" zip "$P/z-picture.png"
run zip "$P/z-document.docx" zip "$P/z-window.zz"
if command -v ffmpeg >/dev/null && ffmpeg -loglevel quiet -encoders | grep -q libmp3lame; then
    S="sine=f=330:d=1[a];anoisesrc=d=1:a=0.08:seed=3[b];[a][b]amix=inputs=2"
    ffmpeg -loglevel error -y -f lavfi -i "$S" -ac 2 -c:a libmp3lame -b:a 96k "$TD/a.mp3" </dev/null
    ffmpeg -loglevel error -y -f lavfi -i "$S" -ar 22050 -c:a libmp3lame -b:a 32k "$TD/b.mp3" </dev/null
    run mp3 "$TD/a.mp3" mp3 "$TD/b.mp3"
fi
for p in $pids; do wait "$p"; done
