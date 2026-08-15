#!/usr/bin/env python3
"""gen_corpus.py — build the pied-piper benchmark corpus.

Time-series files (.f64) are SYNTHETIC, generated from documented physical
models with realistic quantization (real SCADA/telemetry is quantized). Every
file is labeled in MANIFEST.json. Deterministic (fixed seeds), and complete on
its own: nothing here needs a network or a data set you do not have.

Set PP_REAL_DATA_DIR to a directory of your own to add real text and binary
samples to the general corpus. Synthetic prose flatters an LZ codec, so the
general-purpose numbers mean more when they come off documents someone actually
wrote. Unset, that part is simply skipped.
"""
import json
import math
import os
import random
import struct
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, "corpus")
REAL_DATA_DIR = os.environ.get("PP_REAL_DATA_DIR", "")
N = 1_000_000  # samples per synthetic series (8 MB)


def write_f64(name, values):
    path = os.path.join(OUT, name)
    with open(path, "wb") as f:
        f.write(struct.pack("<%dd" % len(values), *values))
    return path


def gen_pv_power():
    """PV plant output, 1 Hz. Diurnal sine envelope + cloud transients
    (Markov on/off) + inverter noise, quantized to 0.1 kW."""
    random.seed(101)
    out = []
    cloud = 1.0
    for i in range(N):
        t = (i % 86400) / 86400.0
        sun = max(0.0, math.sin((t - 0.25) * 2 * math.pi))  # daylight bell
        if random.random() < 0.0008:                        # cloud edge event
            cloud = random.uniform(0.3, 1.0)
        cloud += (1.0 - cloud) * 0.001                      # slow clearing
        p = 5000.0 * sun * cloud + random.gauss(0, 2.0)
        out.append(round(max(0.0, p), 1))
    return write_f64("pv-power.f64", out)


def gen_battery_soc():
    """BESS state-of-charge %, charge/discharge cycles with rest plateaus,
    quantized to 0.01 % (typical BMS reporting)."""
    random.seed(102)
    out = []
    soc, mode, hold = 55.0, +1, 0
    for _ in range(N):
        if hold > 0:
            hold -= 1
        else:
            soc += mode * (0.0008 + random.gauss(0, 0.0001))
            if soc >= 95.0:
                mode, hold = -1, random.randint(200, 3000)
            elif soc <= 12.0:
                mode, hold = +1, random.randint(200, 3000)
        out.append(round(min(100.0, max(0.0, soc)), 2))
    return write_f64("battery-soc.f64", out)


def gen_grid_freq():
    """Grid frequency around 50 Hz, AR(1) mean-reverting process,
    quantized to 0.001 Hz (PMU-class reporting)."""
    random.seed(103)
    out = []
    f = 50.0
    for _ in range(N):
        f += -0.02 * (f - 50.0) + random.gauss(0, 0.002)
        out.append(round(f, 3))
    return write_f64("grid-freq.f64", out)


def gen_noise_worstcase():
    """Adversarial worst case: full-precision uniform floats. The honest
    lower bound — no codec should be expected to compress this."""
    random.seed(104)
    out = [random.random() for _ in range(N // 4)]
    return write_f64("noise-worstcase.f64", out)


def gen_real_general():
    """Real text and binary samples from PP_REAL_DATA_DIR, if it is set: every
    .md under the tree concatenated, and the largest .db in it. Largest, not
    first, because an empty database is a sample of nothing. Returns an empty
    list when unset, and the rest of the corpus stands without it."""
    made = []
    if not os.path.isdir(REAL_DATA_DIR):
        return made
    text, db, db_bytes = [], None, 0
    for root, _, files in os.walk(REAL_DATA_DIR):
        for fn in sorted(files):
            path = os.path.join(root, fn)
            if fn.endswith(".md"):
                with open(path, "rb") as f:
                    text.append(f.read())
            elif fn.endswith(".db") and os.path.getsize(path) > db_bytes:
                db, db_bytes = path, os.path.getsize(path)
    if text:
        p = os.path.join(OUT, "reports-text.dat")
        with open(p, "wb") as f:
            f.write(b"\n".join(text))
        made.append(p)
    if db:
        p = os.path.join(OUT, "sqlite-db.dat")
        with open(db, "rb") as fin, open(p, "wb") as fout:
            fout.write(fin.read())
        made.append(p)
    return made


def gen_interleaved():
    """Four columns written row-major, the shape a SCADA or historian export
    takes. Differencing against the previous SAMPLE subtracts current from
    voltage; only differencing against the same column one row back means
    anything, which is what the codec's stride search has to find."""
    rng = random.Random(105)
    rows = 250_000
    v, a, t, soc = 400.0, 12.0, 31.0, 78.0
    out = []
    for _ in range(rows):
        v += rng.gauss(0, 0.05); a += rng.gauss(0, 0.02)
        t += rng.gauss(0, 0.01); soc += rng.gauss(0, 0.002)
        out += [round(v, 2), round(a, 2), round(t, 1), round(soc, 3)]
    path = os.path.join(OUT, "scada-interleaved.f64")
    with open(path, "wb") as f:
        f.write(struct.pack("<%dd" % len(out), *out))
    return path


def gen_resting():
    """A sensor that mostly does not move: hours of an identical reading broken
    by occasional steps. The residual is a long run of zeros, which is where an
    adaptive coder pulls away from a Huffman one that must spend a whole bit on
    every symbol."""
    rng = random.Random(106)
    out = []
    v = 24.0
    while len(out) < 1_000_000:
        hold = rng.randint(50, 4000)
        out += [round(v, 2)] * hold
        v += rng.choice([-0.05, -0.01, 0.01, 0.05, 0.1])
    out = out[:1_000_000]
    path = os.path.join(OUT, "sensor-resting.f64")
    with open(path, "wb") as f:
        f.write(struct.pack("<%dd" % len(out), *out))
    return path


def gen_timestamped():
    """A timestamp column next to sensor columns. The timestamps are large and
    regular, the sensors small and drifting; both have to survive one shared
    decimal scale, and each needs differencing against its own column."""
    rng = random.Random(107)
    rows = 250_000
    ts = 1_700_000_000_000
    v, a, t = 400.0, 12.0, 31.0
    out = []
    for _ in range(rows):
        ts += 1000
        v += rng.gauss(0, 0.05); a += rng.gauss(0, 0.02); t += rng.gauss(0, 0.01)
        out += [float(ts), round(v, 2), round(a, 2), round(t, 1)]
    path = os.path.join(OUT, "historian-timestamped.f64")
    with open(path, "wb") as f:
        f.write(struct.pack("<%dd" % len(out), *out))
    return path


def gen_nan_gaps():
    """Missing samples arrive as NaN, and a NaN cannot be scaled to an integer.
    One of them used to send the whole block down the XOR path."""
    rng = random.Random(108)
    v = 230.0
    out = []
    for _ in range(1_000_000):
        v += rng.gauss(0, 0.05)
        out.append(float("nan") if rng.random() < 0.05 else round(v, 2))
    path = os.path.join(OUT, "sensor-nan-gaps.f64")
    with open(path, "wb") as f:
        f.write(struct.pack("<%dd" % len(out), *out))
    return path


def main():
    os.makedirs(OUT, exist_ok=True)
    manifest = {}
    for path, origin, model in [
        (gen_pv_power(), "synthetic",
         "PV output 1Hz: diurnal sine * Markov cloud factor + N(0,2) noise, quantized 0.1 kW, seed 101"),
        (gen_battery_soc(), "synthetic",
         "BESS SoC: charge/discharge ramps + rest plateaus, quantized 0.01 %, seed 102"),
        (gen_grid_freq(), "synthetic",
         "Grid frequency: AR(1) mean-reverting around 50 Hz, quantized 0.001 Hz, seed 103"),
        (gen_noise_worstcase(), "synthetic",
         "Uniform full-precision floats — adversarial incompressible bound, seed 104"),
    ]:
        manifest[os.path.basename(path)] = {
            "origin": origin, "model": model,
            "bytes": os.path.getsize(path), "codec": "ts",
        }
    for path, origin, model in [
        (gen_interleaved(), "synthetic",
         "Four sensor columns interleaved row-major (voltage, current, temp, SoC) "
         "as a SCADA dump would write them, quantized, seed 105"),
        (gen_timestamped(), "synthetic",
         "Epoch-millisecond timestamp column beside three sensor columns, "
         "interleaved row-major as a historian export writes them, seed 107"),
        (gen_nan_gaps(), "synthetic",
         "Sensor trace with 5% of samples missing as NaN, the shape a dropped "
         "poll leaves behind, seed 108"),
        (gen_resting(), "synthetic",
         "Sensor mostly at rest: long constant stretches with occasional steps, "
         "quantized 0.01, seed 106"),
    ]:
        manifest[os.path.basename(path)] = {
            "origin": origin, "model": model,
            "bytes": os.path.getsize(path), "codec": "ts",
        }
    for path in gen_real_general():
        manifest[os.path.basename(path)] = {
            "origin": "real (PP_REAL_DATA_DIR)", "model": "verbatim, as supplied",
            "bytes": os.path.getsize(path), "codec": "lz",
        }
    with open(os.path.join(OUT, "MANIFEST.json"), "w") as f:
        json.dump(manifest, f, indent=2)
    for k, v in manifest.items():
        print(f"{k:24s} {v['bytes']:>10,} B  {v['origin']}")


if __name__ == "__main__":
    sys.exit(main())
