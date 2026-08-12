#!/bin/sh
# gen_video_corpus.sh — video corpus via ffmpeg, deterministic and reproducible.
#
# Two categories that answer two DIFFERENT questions. Conflating them is how
# compression claims become dishonest:
#
#   *.mp4  ALREADY COMPRESSED (H.264). Expected ratio ~1.00x. The value of this
#          case is proving the FLOOR: pp must not expand the file, and its raw
#          fallback must engage. Any tool claiming to shrink an H.264 file by a
#          meaningful factor, losslessly, is lying.
#
#   *.y4m  RAW uncompressed YUV420p frames. This is the real compression task,
#          and the only video number worth quoting.
#
# Sizes are kept modest so the corpus regenerates in under a minute.
set -e
cd "$(dirname "$0")"
OUT=corpus
mkdir -p "$OUT"

command -v ffmpeg >/dev/null || { echo "ffmpeg not found; skipping video corpus"; exit 0; }

W=640; H=480; FPS=30

# 1. Synthetic motion + noise, closer to camera content than flat test patterns.
ffmpeg -loglevel error -y -f lavfi -i "testsrc2=size=${W}x${H}:rate=${FPS}:duration=10" \
    -pix_fmt yuv420p "$OUT/video-testsrc2.y4m"
ffmpeg -loglevel error -y -i "$OUT/video-testsrc2.y4m" \
    -c:v libx264 -preset medium -crf 23 -pix_fmt yuv420p "$OUT/video-testsrc2.mp4"

# 2. Flat colour bars: large uniform regions, the easy end of raw video.
ffmpeg -loglevel error -y -f lavfi -i "smptebars=size=${W}x${H}:rate=${FPS}:duration=10" \
    -pix_fmt yuv420p "$OUT/video-smptebars.y4m"
ffmpeg -loglevel error -y -i "$OUT/video-smptebars.y4m" \
    -c:v libx264 -preset medium -crf 23 -pix_fmt yuv420p "$OUT/video-smptebars.mp4"

# Register in the manifest so benchmark.py picks them up with correct labels.
python3 - "$OUT" "$W" "$H" "$FPS" <<'PY'
import json, os, sys
out, w, h, fps = sys.argv[1], sys.argv[2], sys.argv[3], sys.argv[4]
mpath = os.path.join(out, "MANIFEST.json")
m = json.load(open(mpath)) if os.path.exists(mpath) else {}
geom = f"{w}x{h} yuv420p @{fps}fps, 10 s, ffmpeg lavfi"
for name, src in (("testsrc2", "moving patterns + noise"), ("smptebars", "flat colour bars")):
    y4m, mp4 = f"video-{name}.y4m", f"video-{name}.mp4"
    if os.path.exists(os.path.join(out, y4m)):
        m[y4m] = {"origin": "synthetic (ffmpeg)", "codec": "lz",
                  "model": f"RAW uncompressed {src}; {geom}",
                  "bytes": os.path.getsize(os.path.join(out, y4m))}
    if os.path.exists(os.path.join(out, mp4)):
        m[mp4] = {"origin": "synthetic (ffmpeg)", "codec": "lz",
                  "model": f"ALREADY COMPRESSED H.264 crf23 of {src}; {geom}. "
                           "Expected ~1.0x: this measures the floor, not compression.",
                  "bytes": os.path.getsize(os.path.join(out, mp4))}
json.dump(m, open(mpath, "w"), indent=2)
for k in sorted(m):
    if k.startswith("video-"):
        print(f"{k:26s} {m[k]['bytes']:>12,} B  {m[k]['origin']}")
PY
