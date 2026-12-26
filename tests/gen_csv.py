#!/usr/bin/env python3
"""gen_csv.py <dir> [small] — tables as text: tidy ones, and every way of being
untidy that a table codec could trip over. Deterministic."""
import datetime
import math
import os
import random
import sys

out, small = sys.argv[1], len(sys.argv) > 2
N = 150 if small else 1500
r = random.Random(4)


def put(name, data):
    with open(os.path.join(out, name), "wb") as f:
        f.write(data if isinstance(data, bytes) else data.encode("latin-1"))


T0 = datetime.datetime(2023, 12, 30, 21, 58, 0)


def rows(fmt="%Y-%m-%d %H:%M:%S", step=60, n=N, bare=False):
    """time, volts, amperes, their product, a counter, a state, an empty column"""
    g, v, a, kwh = random.Random(7), 230.0, 4.0, 81234.5
    for i in range(n):
        v += g.gauss(0, 0.3)
        a = max(0.0, 4 + 3 * math.sin(i / 90) + g.gauss(0, 0.1))
        kwh += v * a / 60000
        t = T0 + datetime.timedelta(seconds=i * step)
        s = t.strftime(fmt)
        if bare:
            s = "%d/%d/%d %d:%02d" % (t.month, t.day, t.year, t.hour, t.minute)
        yield [s, "%.1f" % v, "%.3f" % a, "%.2f" % (v * a), "%.3f" % kwh, str(1000 + i),
               "RUN" if a > 2 else "IDLE", ""]


HEAD = ["time", "volts", "amps", "watts", "kwh", "seq", "state", "note"]


def table(rs, sep=",", eol="\n"):
    return eol.join(sep.join(x) for x in [HEAD] + list(rs)) + eol


tidy = table(rows())
put("tidy.csv", tidy)
put("crlf.csv", table(rows(), eol="\r\n"))
put("semicolon.csv", table(([c.replace(".", ",") for c in x] for x in rows()), sep=";"))
put("tabs.tsv", table(rows(), sep="\t"))
put("pipes.txt", table(rows(), sep="|"))
put("no-last-newline.csv", tidy[:-1])
put("ends-in-separator.csv", tidy[:-6])
put("cut-in-a-row.csv", tidy[37:-29])
put("us-dates.csv", table(rows(bare=True)))
put("eu-dates.csv", table(rows("%d.%m.%Y %H:%M")))
put("compact-dates.csv", table(rows("%Y%m%d", 86400)))
put("iso-fraction.csv", table(rows("%Y-%m-%dT%H:%M:%S.500Z")))
put("day-steps.csv", table(rows("%Y-%m-%d", 86400)))

# quotes: with separators, line feeds and doubled quotes inside, and one unclosed
q = []
for i, x in enumerate(rows()):
    x[6] = '"%s, line ""%d"""' % (x[6], i % 7) if i % 50 else '"two\nlines"'
    x[1] = '"%s"' % x[1]
    q.append(x)
put("quotes.csv", table(q))
put("open-quote.csv", tidy.replace("RUN", '"RUN', 1))

# rows that are too short, too long or empty, though most agree
g = random.Random(5)
bad = []
for x in rows():
    k = g.randrange(40)
    bad.append(x[:3] if k == 0 else x + ["extra", "", "1"] if k == 1 else [""] if k == 2 else x)
put("ragged.csv", table(bad))
put("comments.csv", "# made by a logger\n# unit: V\n\n" + tidy)

# numbers in every spelling, and too large for any arithmetic
odd = ["0", "-0", "+1", "1e5", "-1.5E-3", ".5", "5.", "-.5", "NaN", "inf", "", "007", "-", ".", "1.2.3", " 12", "12 ",
       "9" * 17, "9" * 18, "9" * 19, "9" * 30, "-" + "9" * 40, "0." + "1" * 40, "123456789012345678.123456789012345678",
       "18446744073709551616", "-9223372036854775808", "1,5".replace(",", "'"), "0x1F", "\xff\xfe", "\0"]
put("odd-numbers.csv", table([str(i), r.choice(odd), r.choice(odd), "%.*f" % (r.randrange(16), r.gauss(0, 10 ** r.randrange(9))),
                              str(r.randrange(-10 ** 18, 10 ** 18)), r.choice(odd), "x", ""] for i in range(N)))
# times that go wrong: impossible dates, year 1 and 9999, jumps back
when = ["2023-02-30 25:61:61", "0001-01-01 00:00:00", "9999-12-31 23:59:59", "2024-02-29 00:00:00", "2023-13-01 00:00:00",
        "2023-1-1 1:1:1", "1969-12-31 23:59:59", "2023-12-31", "", "2023-12-31 23:59:59.123456789"]
w = list(rows())
for x in w:
    if r.randrange(6) == 0:
        x[0] = r.choice(when)
put("odd-times.csv", table(w))
put("last-years.csv", "a,b\n" + "".join("%04d-12-31 23:00:00,%d\n" % (9997 + i // (N // 3 + 1), i) for i in range(N)))
# products of columns that are zero, huge, or change sign
put("products.csv", "a,b,c,d\n" + "".join("%s,%s,%s,%s\n" % (a, b, a * b, a // b if b else "") for a, b in (
    (r.choice((0, 1, -3, 10 ** 8, r.randrange(-999, 999))), r.choice((0, 7, -1, 10 ** 9, r.randrange(1, 99)))) for _ in range(N))))
put("one-separator.csv", ",\n" * N)
put("two-columns.csv", "".join("%d,%d\n" % (i, i * i % 97) for i in range(N)))
put("nine-rows.csv", "a,b\n" * 9)
put("spaces.txt", "".join("%d  %d\n" % (i, i * 3) for i in range(N)))
put("wide.csv", "".join(",".join(str((i * j) % 13) for j in range(300 if small else 4090)) + "\n" for i in range(12)))
put("too-wide.csv", "".join(",".join("1" for _ in range(4200)) + "\n" for i in range(9)))
put("prose.txt", "".join("Well, %s, said the %s, and left.\n" % (r.choice("abcdefgh"), r.choice(("cat", "dog"))) for _ in range(N)))
