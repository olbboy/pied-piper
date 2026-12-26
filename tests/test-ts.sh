#!/bin/sh
# test-ts.sh — columns of doubles: every kind of step, holes, archives of before.
# Run from the repo root (make test).
set -e

PP=${PP:-./pp}
TD="$(mktemp -d)"
trap 'rm -rf "$TD"' EXIT
PASS=0
ok()   { PASS=$((PASS+1)); echo "ok: $1"; }
fail() { echo "FAIL: $1"; exit 1; }
JOBS=$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 2)
size() { wc -c < "$1" | tr -d ' '; }

mkdir "$TD/in" "$TD/small"
python3 tests/gen_ts.py "$TD/in"
python3 tests/gen_ts.py "$TD/small" small

cat > "$TD/rt.sh" <<'EOF'
f=$2; b=$3/rt-$(basename "$f" .f64)
$1 c -q -t 1 --no-verify -k ts "$f" "$b.pp" && $1 d -q -t 1 "$b.pp" "$b.out" && cmp -s "$f" "$b.out" || { echo "$f"; exit 1; }
[ "$(wc -c < "$b.pp")" -le $(($(wc -c < "$f") + 64)) ] || { echo "$f grew"; exit 1; }
rm -f "$b.out"
EOF
find "$TD/in" -name '*.f64' | sort | xargs -P "$JOBS" -I{} sh "$TD/rt.sh" "$PP" {} "$TD" || fail "round trip"
ok "$(ls "$TD/in" | wc -l | tr -d ' ') columns come back bit for bit"

# the same counts under every kind of step cost what they cost as plain decimals
base=$(size "$TD/rt-decimals.pp")
for f in step-600 step-ratio step-rounded step-shifted float32; do
    n=$(size "$TD/rt-$f.pp")
    [ $((n * 100)) -le $((base * 103)) ] || fail "$f: $n bytes, $base as decimals"
done
ok "a hidden step is found: 1/600, 110/273, rounded, shifted, or in float32"
[ "$(size "$TD/rt-few-levels.pp")" -le 40000 ] || fail "few-levels: $(size "$TD/rt-few-levels.pp") bytes"
[ "$(size "$TD/rt-holes.pp")" -le $((base * 90 / 100)) ] || fail "holes: $(size "$TD/rt-holes.pp") bytes"
ok "few different steps are listed, and holes cost less than numbers"
for f in one-empty one-zero one-minus-zero one-same clock; do
    [ "$(size "$TD/rt-$f.pp")" -le 110 ] || fail "$f: $(size "$TD/rt-$f.pp") bytes"
done
[ "$(size "$TD/rt-one-empty.pp")" -le 100 ] && [ "$(size "$TD/rt-one-same.pp")" -le 100 ] || fail "a column of one value"
ok "a column of nothing, or of one value, is under 100 bytes"

# a table is taken apart, and costs no more than its columns in files of their own
sum=0; for i in 0 1 2 3 4 5 6; do sum=$((sum + $(size "$TD/rt-table-7.$i.pp"))); done
[ $(($(size "$TD/rt-table-7.pp") * 100)) -le $((sum * 101)) ] || fail "table-7: $(size "$TD/rt-table-7.pp") bytes, columns $sum"
for f in table-7:7 table-7-cut:7 table-300:300 rows-of-3:3 related:11; do
    $PP c -t 2 -k ts "$TD/in/${f%:*}.f64" "$TD/a.pp" 2>&1 | grep -q "columns=${f#*:} " || fail "${f%:*}: columns not found"
done
$PP c -t 2 -k ts "$TD/in/decimals.f64" "$TD/a.pp" 2>&1 | grep -q "columns=" && fail "columns found in a single one"
{ cat "$TD/in/table-7-cut.f64"; printf 'abc'; } > "$TD/in/table-tail"
for k in "" "-x"; do
    [ -z "$k" ] && t="table-7-cut.f64 table-tail table-300.f64 related-cut.f64" || t="table-7-cut.f64 related-cut.f64"
    for f in $t; do
        s=$TD/in/$f; [ -z "$k" ] || { s=$TD/small.f64; head -c 100000 "$TD/in/$f" > "$s"; }
        for n in 1 3 8; do $PP c -q -t $n $k -k ts "$s" "$TD/t$n.pp"; done
        cmp -s "$TD/t1.pp" "$TD/t3.pp" && cmp -s "$TD/t1.pp" "$TD/t8.pp" || fail "$f $k: depends on the number of threads"
        for n in 1 5; do $PP d -q -t $n "$TD/t1.pp" "$TD/o" && cmp -s "$s" "$TD/o" || fail "$f $k: round trip"; done
    done
done
ok "a table is taken apart into its columns, cut short or not, by any number of threads"

# columns that follow from others cost next to nothing, and no column costs more
sum=0; for i in 0 1 2 3 4 5 6 7 8 9 10; do sum=$((sum + $(size "$TD/rt-related.$i.pp"))); done
[ $(($(size "$TD/rt-related.pp") * 100)) -le $((sum * 45)) ] || fail "related: $(size "$TD/rt-related.pp") bytes, columns $sum"
ok "a product, a ratio, a length and a sum of other columns are seen for what they are"

# ts_mix.c, on columns -x would keep so and on others
${CC:-cc} -O2 -std=c99 -Wall -Wextra -pthread ${MIX_FLAGS} -o "$TD/mix" tests/mix.c $(ls src/*.c | grep -v pp_main) -lm
for f in $(ls "$TD/in" | grep '\.f64$' | grep -v '\.[0-9]*\.f64$\|^one-\|^short\|-cut\|^noise'); do
    case $f in table-7.*) c=7 ;; table-300.*) c=300 ;; rows-*) c=3 ;; related-*) c=4 ;; related.*) c=11 ;; turned.*|echo.*) c=2 ;; *) c=1 ;; esac
    echo "$TD/in/$f:$c"
done | xargs -P "$JOBS" -n 5 "$TD/mix" > "$TD/mixed" || fail "columns coded under many contexts"
ok "$(awk '{n += $1} END {print n}' "$TD/mixed") columns coded under many contexts come back, and damage stays within bounds"

$PP c -q -t 1 -x -k ts "$TD/in/echo.f64" "$TD/echo.x" && $PP d -q "$TD/echo.x" "$TD/o" && cmp -s "$TD/in/echo.f64" "$TD/o" || fail "echo with -x"
[ $(($(size "$TD/echo.x") * 100)) -le $(($(size "$TD/rt-echo.pp") * 65)) ] || fail "echo: $(size "$TD/echo.x") bytes with -x, $(size "$TD/rt-echo.pp") without"
ok "-x sees a column take a step of its own whenever another does"

# -x has longer blocks, and is no larger for it: a table and a single column
for f in turned turned.1; do
    $PP c -q -t 1 -x -k ts "$TD/in/$f.f64" "$TD/$f.x" && $PP d -q -t 3 "$TD/$f.x" "$TD/o" && cmp -s "$TD/in/$f.f64" "$TD/o" || fail "$f with -x"
    [ "$(size "$TD/$f.x")" -le $(($(size "$TD/rt-$f.pp") + 8)) ] || fail "$f: $(size "$TD/$f.x") bytes with -x, $(size "$TD/rt-$f.pp") without"
done
ok "-x is no larger than doing without, in blocks longer than others have"

# the columns of a table are read side by side, each a few thousand rows behind
# those it needs; and a processor without AVX2 comes to the same numbers
for f in related table-7 table-300 rows-with-holes turned echo; do
    $PP c -q -t 4 -x -k ts "$TD/in/$f.f64" "$TD/$f.y"
    for t in 1 2 3 8; do
        timeout 120 $PP d -q -t $t "$TD/$f.y" "$TD/o" && cmp -s "$TD/in/$f.f64" "$TD/o" || fail "$f with -x, read by $t threads"
    done
    PP_PLAIN=1 $PP d -q "$TD/$f.y" "$TD/o" && cmp -s "$TD/in/$f.f64" "$TD/o" || fail "$f with -x, read without AVX2"
    PP_PLAIN=1 $PP c -q -t 1 -x -k ts "$TD/in/$f.f64" "$TD/o" && cmp -s "$TD/$f.y" "$TD/o" || fail "$f with -x, another archive without AVX2"
done
${CC:-cc} -O2 -std=c99 -Wall -Wextra ${MIX_FLAGS} -o "$TD/ols" tests/ols.c src/cm.c && n=$("$TD/ols") || fail "fits with and without AVX2"
ok "-x tables come back on any number of threads, and the same without AVX2 ($n fits compared)"

# archives written before ts_grid.c
base64 -d < tests/ts-v1.b64 > "$TD/v1.tar" && (cd "$TD" && gzip -dc v1.tar | tar xf -)
for f in decimals holes noise; do
    $PP d -q "$TD/v1/$f.pp" "$TD/o" && cmp -s "$TD/v1/$f.f64" "$TD/o" || fail "old archive $f"
done
# and before ts_table.c: rows of three in one stream, rows of seven through codec_tsx.c
base64 -d < tests/ts-v2.b64 > "$TD/v2.tar" && (cd "$TD" && gzip -dc v2.tar | tar xf -)
for f in rows-of-3.pp:rows-of-3 table-7-x.pp:table-7; do
    $PP d -q "$TD/v2/${f%:*}" "$TD/o" && cmp -s "$TD/v2/${f#*:}.f64" "$TD/o" || fail "old archive ${f%:*}"
done
# and before ts_join.c: a table whose columns were coded each by itself
base64 -d < tests/ts-v3.b64 > "$TD/v3.tar" && (cd "$TD" && gzip -dc v3.tar | tar xf -)
for f in related related-x; do
    $PP d -q "$TD/v3/$f.pp" "$TD/o" && cmp -s "$TD/v3/related.f64" "$TD/o" || fail "old archive $f"
done
ok "archives of earlier versions are read"

for f in step-600 few-levels rows-with-holes changes; do
    $PP c -q -t 1 -k ts "$TD/in/$f.f64" "$TD/a.pp"; $PP c -q -t 4 -k ts "$TD/in/$f.f64" "$TD/b.pp"
    cmp -s "$TD/a.pp" "$TD/b.pp" || fail "archive depends on the number of threads"
done
$PP c -t 1 -k ts "$TD/in/holes.f64" "$TD/a.pp" 2>&1 | grep -q verified || fail "ts does not read back what it wrote"
ok "same archive on any number of threads, read back before it counts"

# --- a damaged archive never comes back as a wrong file ---
python3 - "$PP" "$TD" <<'EOF' || fail "damage accepted"
import os, random, subprocess, sys
from concurrent.futures import ThreadPoolExecutor
pp, td = sys.argv[1:]
r = random.Random(3)
jobs = []
for name in ("echo", "step-600", "step-rounded", "few-levels", "float32", "bad-values", "rows-with-holes", "one-same", "table-7", "table-300", "related", "turned"):
    arc, src = td + "/x.pp", td + ("/in/" if name in ("turned", "echo") else "/small/") + name + ".f64"
    orig = open(src, "rb").read()
    if name in ("turned", "echo"):
        arc = td + "/" + name + ".x"            # columns in parts, or under many contexts
    else:
        subprocess.run([pp, "c", "-q", "-k", "ts", src, arc], check=True)
    good = open(arc, "rb").read()
    assert good[40] in (2, 3, 4, 9) or name == "bad-values", name
    for i in range(48):
        d = bytearray(good)
        if i % 4 == 3:
            d = d[:r.randrange(36, len(d))]
        else:
            d[r.randrange(36, min(len(d), 70)) if i % 4 else r.randrange(len(d))] ^= 1 << r.randrange(8)
        jobs.append((len(jobs), name, bytes(d), orig))


def attempt(job):
    n, name, d, orig = job
    src, dst = "%s/y%d.pp" % (td, n), "%s/y%d.out" % (td, n)
    open(src, "wb").write(d)
    rc = subprocess.run([pp, "d", "-q", "-t", "14"[n % 2], src, dst], capture_output=True, timeout=120).returncode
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

echo "ALL $PASS TS TESTS PASSED"
