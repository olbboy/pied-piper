#!/bin/sh
# test-csv.sh — tables as text, column by column: whole, untidy, cut and
# damaged. Run from the repo root (make test).
set -e

PP=${PP:-./pp}
TD="$(mktemp -d)"
trap 'rm -rf "$TD"' EXIT
PASS=0
ok()   { PASS=$((PASS+1)); echo "ok: $1"; }
fail() { echo "FAIL: $1"; exit 1; }
JOBS=$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 2)

mkdir "$TD/in" "$TD/small"
python3 tests/gen_csv.py "$TD/in"
python3 tests/gen_csv.py "$TD/small" small
method() { od -An -tu1 -j40 -N1 "$1" | tr -d ' \n'; }        # of an archive's first block

cat > "$TD/rt.sh" <<'EOF'
f=$2; b=$3/rt-$(basename "$f")
$1 c -q -t 1 --no-verify -x "$f" "$b.pp" && $1 d -q -t 1 "$b.pp" "$b.out" && cmp -s "$f" "$b.out" || { echo "$f"; exit 1; }
[ "$(wc -c < "$b.pp")" -le $(($(wc -c < "$f") + 64)) ] || { echo "$f grew"; exit 1; }
rm -f "$b.out"
EOF
find "$TD/in" -type f | sort | xargs -P "$JOBS" -I{} sh "$TD/rt.sh" "$PP" {} "$TD" || fail "round trip"
ok "$(ls "$TD/in" | wc -l | tr -d ' ') files come back byte for byte"

for f in tidy.csv crlf.csv semicolon.csv tabs.tsv pipes.txt no-last-newline.csv cut-in-a-row.csv us-dates.csv \
         quotes.csv ragged.csv comments.csv odd-numbers.csv odd-times.csv wide.csv; do
    [ "$(method "$TD/rt-$f.pp")" = 8 ] || fail "$f not taken for a table"
done
for f in spaces.txt too-wide.csv; do
    [ "$(method "$TD/rt-$f.pp")" != 8 ] || fail "$f taken for a table"
done
ok "tables are recognised by what is in them"

# a clock costs next to nothing, however it is written
for f in tidy.csv us-dates.csv iso-fraction.csv; do
    cut -d, -f1,8 "$TD/in/$f" > "$TD/clock"
    $PP c -q -x "$TD/clock" "$TD/c.pp"
    [ "$(wc -c < "$TD/c.pp")" -le 220 ] || fail "clock of $f: $(wc -c < "$TD/c.pp") bytes"
done
ok "a regular clock is foreseen, over midnight and new year"

cat "$TD"/in/tidy.csv "$TD"/in/tidy.csv "$TD"/in/ragged.csv > "$TD/several"
i=0; while [ $i -lt 3 ]; do cat "$TD/several" "$TD/several" > "$TD/x"; mv "$TD/x" "$TD/several"; i=$((i+1)); done
$PP c -q -x -b 1 -t 1 "$TD/several" "$TD/a.pp" & p1=$!
$PP c -q -x -b 1 -t 4 "$TD/several" "$TD/b.pp" & p2=$!
wait $p1; wait $p2
cmp -s "$TD/a.pp" "$TD/b.pp" || fail "archive depends on the number of threads"
$PP d -q -t 4 "$TD/a.pp" "$TD/o"; cmp -s "$TD/several" "$TD/o" || fail "blocks that begin inside a row"
ok "blocks cut anywhere, on any number of threads"

# --- a damaged archive never comes back as a wrong file ---
python3 - "$PP" "$TD" <<'EOF' || fail "damage accepted"
import os, random, subprocess, sys
from concurrent.futures import ThreadPoolExecutor
pp, td = sys.argv[1:]
r = random.Random(3)
jobs = []
for name in ("tidy.csv", "ragged.csv", "quotes.csv", "odd-numbers.csv", "wide.csv"):
    arc, orig = td + "/x.pp", open(td + "/small/" + name, "rb").read()
    subprocess.run([pp, "c", "-q", "-x", td + "/small/" + name, arc], check=True)
    good = open(arc, "rb").read()
    assert good[40] == 8, name
    for i in range(48):
        d = bytearray(good)
        if i % 4 == 3:
            d = d[:r.randrange(36, len(d))]
        else:
            d[r.randrange(36, 60) if i % 4 == 0 else r.randrange(len(d))] ^= 1 << r.randrange(8)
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

echo "ALL $PASS CSV TESTS PASSED"
