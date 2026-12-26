#!/bin/sh
# run.sh <seconds> <fuzzer>... — runs the fuzzers side by side (make fuzz).
# Exits non-zero if one of them found something; the input is left in the
# current directory as crash-*, slow-* or timeout-*.
set -e
SECONDS_EACH=$1; shift
TD="$(mktemp -d)"
trap 'rm -rf "$TD"' EXIT
mkdir "$TD/fx" "$TD/packed" "$TD/seeds"
python3 tests/gen_fixtures.py "$TD/fx"
python3 tests/gen_packed.py "$TD/packed" small
python3 tests/gen_csv.py "$TD/fx" small
python3 tests/gen_ts.py "$TD/fx" small
if command -v ffmpeg >/dev/null && ffmpeg -loglevel quiet -encoders | grep -q libmp3lame; then
    ffmpeg -loglevel error -y -f lavfi -i "sine=f=330:d=1" -ac 2 -c:a libmp3lame -b:a 96k "$TD/fx/a.mp3" </dev/null
    ffmpeg -loglevel error -y -f lavfi -i "sine=f=330:d=1" -ar 22050 -c:a libmp3lame -b:a 32k "$TD/fx/b.mp3" </dev/null
fi
python3 tests/fuzz/gen_seeds.py ./pp "$TD/fx" "$TD/seeds"
${CC:-cc} -O2 -std=c99 -pthread -o "$TD/mix" tests/mix.c $(ls src/*.c | grep -v pp_main) -lm
MIX_SEEDS="$TD/seeds/block" "$TD/mix" "$TD/fx/echo.f64:2" "$TD/fx/table-7.f64:7" "$TD/fx/related.f64:11" "$TD/fx/holes.f64" \
    "$TD/fx/step-lost.f64" "$TD/fx/tiny.f64" "$TD/fx/few-levels.f64" "$TD/fx/float32-raw.f64" "$TD/fx/computed.f64"
cp tests/fuzz/found/*.pp "$TD/seeds/archive/"
python3 - "$TD" <<'EOF'
import base64, io, sys, zipfile
z = zipfile.ZipFile(io.BytesIO(base64.b64decode(open("tests/office.b64").read())))
for n in z.namelist():
    open(sys.argv[1] + ("/seeds/archive/" if n.endswith(".pp") else "/packed/") + n, "wb").write(z.read(n))
EOF
for f in 7z9 zopfli; do ./pp c -q -k zip "$TD/packed/$f.zip" "$TD/seeds/archive/$f.pp"; done
mkdir "$TD/seeds/pack"
for f in "$TD/packed"/*; do { printf '\0'; cat "$f"; } > "$TD/seeds/pack/$(basename "$f")"; done
case " $* " in *" pack "*) PP_SEED_DIR="$TD/seeds/pack" ./fuzz-pack "$TD/seeds/pack"/* >/dev/null 2>&1 || true ;; esac
pids=""
for t in "$@"; do
    mkdir -p "fuzz-corpus/$t"
    ASAN_OPTIONS=quarantine_size_mb=16 "./fuzz-$t" -max_total_time="$SECONDS_EACH" -timeout=30 -max_len=6000 \
        -rss_limit_mb=3000 "fuzz-corpus/$t" "$TD/seeds/$t" > "fuzz-corpus/$t.log" 2>&1 &
    pids="$pids $!"
done
bad=0
for p in $pids; do wait "$p" || bad=1; done
for t in "$@"; do echo "$t: $(grep -E 'DONE|SUMMARY' "fuzz-corpus/$t.log" | tail -1)"; done
exit $bad
