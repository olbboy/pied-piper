# pied-piper: bộ nén lossless middle-out block-parallel (C99)

Vị trí: `tools/pied-piper/`. Build: `make`. Test: `make test`. Demo trọn gói: `sh bench/demo.sh`.

## Sản phẩm là gì

CLI `pp` nén/giải nén lossless, viết bằng C99 thuần (~1.100 dòng, không phụ thuộc thư viện ngoài), hai codec:

| Codec | Dữ liệu mục tiêu | Kỹ thuật |
|---|---|---|
| `ts` | Chuỗi float64 time-series (telemetry BESS/EMS/SCADA) | Decimal detection → scale int64 → delta hoặc delta-of-delta (chọn theo bit cost đo được) → zigzag → Huffman residual hoặc bucket varint (chọn theo cost); fallback XOR kiểu Gorilla cho dữ liệu không decimal |
| `lz` | Byte tổng quát (text, binary) | LZSS cửa sổ 64KB, hash-chain, match 3–130 + canonical Huffman 384 ký hiệu; fallback raw block cho dữ liệu không nén được |

## "Middle-out" nghĩa là gì ở đây (định nghĩa trung thực)

Mọi block (512KB ts / 1MB lz) được nén với **zero context** từ block bên cạnh. Hệ quả: nén và giải nén khởi động được ở mọi ranh giới block cùng lúc, từ giữa, hai đầu, mọi nơi. Đổi lại mất một ít ratio (không match xuyên block). Lợi ích đo được:

- Scaling 64MB telemetry: 792 MB/s (1 luồng) → **6.4–7.3 GB/s** (16 luồng)
- Random-access decode: giải nén 1 block bất kỳ không cần các block trước (gzip không làm được)
- Output determinist theo mọi số luồng (test cover)

CRC32 cũng tính per-block trong worker rồi gộp bằng `crc32_combine` (thuật toán zlib), không còn khâu tuần tự nào ngoài I/O.

## Kết quả benchmark (máy 18 nhân, macOS; Weissman: α=1, baseline gzip -6, đơn vị ms)

| Corpus | Nguồn gốc | pp ratio | gzip | zstd -3 | pp Weissman |
|---|---|---:|---:|---:|---:|
| pv-power.f64 | synthetic, có nhãn mô hình | **10.02x** | 4.90x | 4.39x | **6.19** |
| battery-soc.f64 | synthetic | **60.44x** | 27.87x | 33.27x | **4.77** |
| grid-freq.f64 | synthetic | **20.29x** | 9.95x | 7.61x | **4.77** |
| noise-worstcase.f64 | synthetic, adversarial | 1.10x | 1.06x | 1.06x | 2.44 |
| reports-text.dat | thật (repo này) | 3.06x (lz) | 3.14x | 3.98x | 1.32 |
| sqlite-db.dat | thật (repo này) | 3.64x (lz) | 3.89x | 4.28x | 1.05 |

Đọc số cho đúng: codec `ts` thắng áp đảo trong niche telemetry quantized (vừa ratio vừa tốc độ ~1.2–1.4 GB/s đơn file). Codec `lz` chỉ ngang gzip về ratio và thua zstd, nó là codec đồng hành, không phải sản phẩm chính. File noise cho thấy sàn trung thực: dữ liệu không có dư thừa thì không nén được.

## Ranh giới trung thực (bất khả xâm phạm)

1. **Không tồn tại universal compressor.** Nguyên lý chuồng bồ câu: nén được input này thì phải nở input khác. Mọi ratio đều là per-corpus.
2. Weissman score **đổi theo đơn vị thời gian** (khiếm khuyết của chính công thức), luôn khai báo α=1, baseline gzip -6, ms, chỉ đo thời gian nén.
3. Corpus telemetry là **synthetic có nhãn** (mô hình vật lý + quantization ghi trong `bench/corpus/MANIFEST.json`, seed cố định). Chưa có số liệu trên telemetry sản xuất thật, xem câu hỏi mở.
4. Điểm Weissman cao chủ yếu đến từ vế tốc độ so với gzip; so với zstd làm baseline, điểm sẽ thấp hơn đáng kể.

## Cấu trúc mã

```
tools/pied-piper/
├── Makefile
├── src/
│   ├── pp_main.c      # CLI, container PPMO v1, pthread pipeline, CRC combine
│   ├── bitio.h        # bit reader/writer MSB-first
│   ├── crc32.h        # CRC-32 slice-by-8 + crc32_combine
│   ├── huffman.h      # canonical Huffman dùng chung (length-limited 15 bit)
│   ├── codec_ts.{h,c} # codec time-series (INT mode + XOR fallback)
│   └── codec_lz.{h,c} # codec LZSS + Huffman
├── tests/test-roundtrip.sh   # 17 test: edge case, corruption, determinism
└── bench/
    ├── gen_corpus.py  # corpus có manifest nguồn gốc
    ├── benchmark.py   # ratio/throughput/Weissman vs gzip/zstd/lz4
    └── demo.sh        # demo một lệnh
```

## Định dạng container PPMO v1

Header 32 byte (magic, version, codec, orig_size, crc32, block_bytes, nblocks, tail_len) + bảng `u32 comp_size[nblocks]` + payload các block + tail raw (phần dư <8 byte của ts). Bảng size chính là chỉ mục random-access.

## Lộ trình sau demo (chưa làm, tránh YAGNI)

Streaming API (hiện đọc cả file vào RAM) · cột timestamp int64 riêng · lazy matching + offset Huffman cho lz · bindings Python · fuzzing (afl/libFuzzer) trước khi dùng production.
