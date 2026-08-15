# Báo cáo demo đầu tiên: pied-piper, bộ nén lossless middle-out thật bằng C

Ngày: 2026-08-13 · Trạng thái: **demo đạt, mọi gate pass** · Mã nguồn: `tools/pied-piper/` · Docs: `docs/pied-piper-compressor.md`

## Kết quả so với gate đã chốt

| Gate (chốt ở Inquiry Charter) | Kết quả | Bằng chứng |
|---|---|---|
| Round-trip bit-exact toàn corpus | **PASS** 17/17 test, gồm NaN/Inf, file rỗng, tail lẻ byte, corruption bị phát hiện | `make test` |
| Ratio ≥ gzip trên telemetry | **PASS** cả 3 file: 10.0x vs 4.9x · 60.4x vs 27.9x · 20.3x vs 9.9x | `bench/results.json` |
| Scaling đa luồng đo được | **PASS** 792 MB/s → 6.4–7.3 GB/s (1→16 luồng, 64MB) | `bench/demo.sh` bước 4 |
| Weissman đúng công thức, khai báo α/baseline/đơn vị | **PASS** α=1, gzip -6, ms, chỉ đo thời gian nén | `bench/benchmark.py` |
| Ranh giới trung thực trong docs | **PASS** pigeonhole + per-corpus + unit-dependence ghi rõ | docs §Ranh giới |

## Số liệu chính (máy 18 nhân; Weissman: gzip -6 = 1.000)

| Corpus | pp(ts) ratio | pp MB/s | gzip | zstd -3 | pp Weissman | zstd Weissman |
|---|---:|---:|---:|---:|---:|---:|
| pv-power (synthetic, nhãn mô hình) | **10.02x** | 1385 | 4.90x | 4.39x | **6.19** | 1.58 |
| battery-soc (synthetic) | **60.44x** | 1280 | 27.87x | 33.27x | **4.77** | 2.10 |
| grid-freq (synthetic) | **20.29x** | 1167 | 9.95x | 7.61x | **4.77** | 1.22 |
| noise adversarial (sàn trung thực) | 1.10x | 403 | 1.06x | 1.06x | 2.44 | 1.93 |
| reports-text (thật, repo), pp(lz) | 3.06x | 150 | 3.14x | 3.98x | 1.32 | 2.10 |
| sqlite-db (thật, repo), pp(lz) | 3.64x | 92 | 3.89x | 4.28x | 1.05 | 1.70 |

"Weissman score in the fives" của phim: đạt 6.19/4.77/4.77 trên đúng niche, một cách trung thực, nhưng phải nói rõ điểm cao phần lớn nhờ vế tốc độ so với gzip chậm; nếu lấy zstd làm baseline, điểm sẽ khiêm tốn hơn nhiều. Đây chính là bài học §1.3 của báo cáo research trước: thước đo tương đối thì thao túng được bằng cách chọn baseline.

## Vòng lặp cải tiến đã chạy (3 iteration, mỗi vòng do đo đạc dẫn đường)

| # | Vấn đề đo được | Giải pháp | Kết quả |
|---|---|---|---|
| 1 | XOR Gorilla chỉ 1.18x trên decimal quantized (bước 0.01 không dyadic, mantissa nhiễu loạn) | Decimal detection → scale int64 → delta/dod chọn theo bit cost | pv-power 1.18x → 8.01x |
| 2 | Bucket varint phí ~5 bit/mẫu so với entropy residual; grid-freq thua gzip | Huffman hóa residual (escape 255), chọn huffman/plain theo cost; tách `huffman.h` dùng chung | grid-freq 8.6x → 20.3x; battery-soc 39x → 60x |
| 3 | Scaling chỉ 1.48x/8 luồng: CRC bytewise tuần tự nuốt lợi ích song song (Amdahl) | CRC slice-by-8, tính per-block trong worker, gộp bằng `crc32_combine` | 552 MB/s → 5.1–7.3 GB/s |

Một bug thật bị bắt trong quá trình: encoder ghi `m0` trước bảng Huffman, decoder đọc ngược thứ tự, CRC gate chặn đúng, test suite bắt đúng, sửa một dòng.

## Trung thực về giới hạn

- Ba corpus telemetry là **synthetic có nhãn** (mô hình vật lý, seed cố định trong `MANIFEST.json`); hai corpus general là dữ liệu thật của repo. Chưa có số trên telemetry sản xuất.
- pp(lz) thua zstd rõ ràng trên dữ liệu tổng quát (3.06x vs 3.98x), nó là codec đồng hành, không phải claim cạnh tranh.
- Không có universal ratio; file noise 1.10x là sàn được phô ra chứ không giấu.
- Benchmark đo full process wall time như nhau cho mọi tool, median ≥5 lần chạy, verify round-trip từng tool trước khi tính số.

## Chạy demo

```bash
cd tools/pied-piper && sh bench/demo.sh
```

## Câu hỏi chưa giải quyết

1. **Dữ liệu thật:** cần một file telemetry BESS/EMS production (CSV/parquet xuất từ SCADA) để thay corpus synthetic, con số bán hàng chỉ nên phát ngôn sau khi đo trên dữ liệu thật.
2. **Baseline công bằng hơn:** có nên công bố thêm Weissman với baseline zstd -3 bên cạnh gzip -6 (số sẽ thấp hơn nhưng khó bị chê là chọn baseline yếu)?
3. **Hướng sản phẩm hóa:** streaming API hay bindings Python trước?
4. Fuzzing (afl/libFuzzer) là bắt buộc trước khi nhận input không tin cậy, chưa chạy ở demo này.
