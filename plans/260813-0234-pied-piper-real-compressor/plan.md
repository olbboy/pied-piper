# Plan: pied-piper, bộ nén lossless thật bằng C, middle-out block-parallel

Status: completed (first demo delivered, all gates pass — see plans/reports/demo-260813-0234-pied-piper-first-demo-report.md)
Decisions (user): Phase 1 time-series → Phase 2 general LZ · optimize Weissman-balanced · demo = CLI + benchmark report.

## Phases

| # | Phase | Output | Gate |
|---|-------|--------|------|
| 1 | Core scaffold | Makefile, bitio.h, crc32.h, container, pthread CLI | compiles clean `-Wall -Wextra` |
| 2 | TS codec | codec_ts.c, Gorilla XOR f64, block-independent | round-trip bit-exact incl. NaN/Inf/const |
| 3 | LZ codec | codec_lz.c, LZSS 64KB window + canonical Huffman + raw fallback | round-trip bit-exact incl. random bytes |
| 4 | Tests | tests/test-roundtrip.sh edge cases | 100% pass |
| 5 | Bench | gen_corpus.py + benchmark.py (Weissman vs gzip -6, α=1, ms) | telemetry ratio ≥ gzip |
| 6 | Demo + docs | bench report → plans/reports/, docs/pied-piper-compressor.md | gates + honest boundaries stated |

## Architecture

- `tools/pied-piper/src/`: bitio.h (MSB-first bit I/O), crc32.h, codec_ts.{h,c}, codec_lz.{h,c}, pp_main.c (container + threads + CLI)
- Container PPMO v1: magic u32, version u8, codec u8, flags u16, orig u64, crc32 u32, block_bytes u32, nblocks u32, tail u32, comp_sizes[], payloads, tail-raw
- Middle-out (honest def): blocks share zero context → compress/decompress starts at any block boundary in parallel; random-access decode is a real feature gzip lacks
- TS codec: value[0] raw; then XOR w/ prev; '0'=same; '10'+sig bits in prev window; '11'+5b lead+6b siglen+bits
- LZ codec: greedy hash-chain (2^15 heads, chain≤64), tokens lit 0-255 / match 256+len-3 (3..130), offset raw 16b, canonical Huffman ≤15b, per-block raw fallback

## Honest boundaries (non-negotiable)

- No universal-ratio claims; per-corpus reporting only; pigeonhole stated in docs
- Weissman score: declare α=1, baseline gzip -6, time unit ms, compression time only
- Synthetic corpus labeled synthetic; real corpus from repo files/DB

## Risks

- Huffman length-limit >15 → freq-halving rebuild loop
- Incompressible input → raw block fallback (bounded expansion +1B/block)
- TS input not multiple of 8 → tail-raw bytes in container
