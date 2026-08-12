# pied-piper: bộ nén lossless middle-out block-parallel (C99)

Vị trí: `tools/pied-piper/`. Build `make`, test `make test`, test file nặng `make test-heavy`, demo trọn gói `make demo`.

## Sản phẩm là gì

CLI `pp` nén/giải nén lossless, viết bằng C99 thuần (~1.400 dòng, không phụ thuộc thư viện ngoài), hai codec:

| Codec | Dữ liệu mục tiêu | Kỹ thuật |
|---|---|---|
| `ts` | Chuỗi float64 time-series (telemetry BESS/EMS/SCADA) | Decimal detection → scale int64 → delta hoặc delta-of-delta (chọn theo bit cost đo được) → zigzag → Huffman residual hoặc bucket varint (chọn theo cost); fallback XOR kiểu Gorilla cho dữ liệu không decimal |
| `lz` | Byte tổng quát (text, binary, raw video) | LZSS hash-chain thích ứng + mã hóa entropy cả length lẫn distance kiểu deflate (length 4–65538, distance tới 4M, hai bảng canonical Huffman/block); fallback raw block cho dữ liệu không nén được |

## Hai điều "middle-out" mua được, và cái giá của nó

Mọi block (512KB ts / 1MB lz) được nén với **zero context** từ block bên cạnh. Nén và giải nén khởi động được ở mọi ranh giới block cùng lúc. Ba hệ quả đo được:

Thứ nhất là thông lượng. Scaling 64MB telemetry: 792 MB/s một luồng lên 6.4–7.3 GB/s ở 16 luồng, output determinist theo mọi số luồng.

Thứ hai là random-access decode: giải nén một block bất kỳ không cần các block trước. Bảng size trong container chính là chỉ mục. gzip không làm được điều này.

Thứ ba là **streaming với RAM hằng số**. Dữ liệu chảy theo "wave" gồm `nthreads` block, bảng size ghi placeholder rồi patch bằng seek ngược. Bộ nhớ đỉnh là O(nthreads × block size), độc lập kích thước file:

| File | RSS đỉnh nén (ts) | RSS đỉnh nén (lz) | RSS đỉnh giải nén |
|---|---:|---:|---:|
| 64 MB | 33 MB | 120 MB | 12 MB |
| 4 GB | 36 MB | 125 MB | 12–24 MB |

File gấp 64 lần, RAM gần như không đổi. `make test-heavy` khẳng định bất biến này bằng trần RSS 500MB.

Cái giá phải trả: không match xuyên block, nên dữ liệu có dư thừa tầm rất xa mất một phần ratio. Đây là đánh đổi có chủ ý.

## Kết quả benchmark (máy 18 nhân, macOS; Weissman: α=1, baseline gzip -6, đơn vị ms)

### Telemetry (codec ts)

| Corpus | Nguồn gốc | pp ratio | gzip | zstd -3 | pp MB/s | pp Weissman |
|---|---|---:|---:|---:|---:|---:|
| pv-power.f64 | synthetic, có nhãn mô hình | **10.02x** | 4.90x | 4.39x | 1524 | **6.55** |
| battery-soc.f64 | synthetic | **60.44x** | 27.87x | 33.27x | 1343 | **4.95** |
| grid-freq.f64 | synthetic | **20.29x** | 9.95x | 7.61x | 1283 | **5.03** |
| noise-worstcase.f64 | synthetic, adversarial | 1.10x | 1.06x | 1.06x | 431 | 2.54 |

### Dữ liệu tổng quát và video (codec lz)

| Corpus | Loại | pp ratio | gzip | zstd -3 | pp Weissman |
|---|---|---:|---:|---:|---:|
| video-smptebars.y4m | **RAW** video, vệt màu phẳng | **2030.64x** | 174.87x | 1632.50x | **20.47** |
| video-testsrc2.y4m | **RAW** video, chuyển động + nhiễu | **23.46x** | 21.50x | 24.75x | 1.66 |
| reports-text.dat | thật (repo này), markdown | **4.20x** | 3.14x | 3.98x | 1.36 |
| sqlite-db.dat | thật (repo này), binary | **4.18x** | 3.89x | 4.28x | 0.95 |
| video-testsrc2.mp4 | **ĐÃ NÉN** H.264 | 1.002x | 1.002x | 1.002x | 0.85 |

## Ranh giới trung thực (bất khả xâm phạm)

**1. pp KHÔNG nén được MP4, H.264, JPEG, ZIP.** Con số 1.002x trên `video-testsrc2.mp4` là **kết quả đúng, không phải thất bại**. Dữ liệu đó đã là đầu ra của một entropy coder, gần như không phân biệt được với nhiễu ngẫu nhiên. gzip và zstd cũng cho đúng 1.002x. Bất kỳ công cụ nào tuyên bố nén lossless file H.264 nhỏ đi đáng kể đều đang nói dối. Đây chính là chỗ Pied Piper trong phim gian lận: demo "132GB → 24GB video 3D" mà không nói input đã nén hay chưa.

**2. Con số video duy nhất đáng trích dẫn là Y4M raw.** Mọi số phải kèm độ phân giải và chroma format: corpus ở đây là 640×480 yuv420p @30fps, 10 giây, sinh bằng ffmpeg lavfi.

**3. Không tồn tại universal compressor.** Nguyên lý chuồng bồ câu: nén được input này thì phải nở input khác. Mọi ratio đều là per-corpus.

**4. Weissman score đổi theo đơn vị thời gian** (khiếm khuyết của chính công thức). Luôn khai báo α=1, baseline gzip -6, ms, chỉ đo thời gian nén. Điểm cao phần lớn đến từ vế tốc độ so với gzip; lấy zstd làm baseline thì điểm thấp hơn nhiều.

**5. Corpus telemetry là synthetic có nhãn** (mô hình vật lý + quantization ghi trong `bench/corpus/MANIFEST.json`, seed cố định). Chưa có số liệu trên telemetry sản xuất thật.

**6. Điểm yếu đã biết:** trên dữ liệu không nén được, pp(lz) chậm hơn gzip (60 vs 47 MB/s sau khi thêm chain thích ứng, trước đó là 34). Trên `sqlite-db.dat` Weissman 0.95 tức là thua gzip khi tính cả tốc độ.

## Cấu trúc mã

```
tools/pied-piper/
├── Makefile                      # make / test / test-heavy / corpus / demo
├── src/
│   ├── pp_main.c      # CLI, container PPMO v1, wave streaming, CRC combine
│   ├── bitio.h        # bit reader/writer MSB-first
│   ├── crc32.h        # CRC-32 slice-by-8 + crc32_combine
│   ├── huffman.h      # canonical Huffman dùng chung (length-limited 15 bit)
│   ├── codec_ts.{h,c} # codec time-series (INT mode + XOR fallback)
│   └── codec_lz.{h,c} # codec LZSS + length/distance entropy coding
├── tests/
│   ├── test-roundtrip.sh   # 17 test: edge case, corruption sweep, determinism
│   └── test-heavy.sh       # 4GB round-trip + trần RSS
└── bench/
    ├── gen_corpus.py       # corpus telemetry + dữ liệu thật, có manifest
    ├── gen_video_corpus.sh # corpus video qua ffmpeg (raw y4m + mp4 đã nén)
    ├── benchmark.py        # ratio/throughput/Weissman vs gzip/zstd/lz4
    └── demo.sh             # demo một lệnh
```

## Định dạng container PPMO v1

Header 32 byte (magic, version, codec, orig_size, crc32, block_bytes, nblocks, tail_len) + bảng `u32 comp_size[nblocks]` + payload các block + tail raw (phần dư <8 byte của ts). Bảng size chính là chỉ mục random-access. Khi nén streaming, bảng được ghi placeholder rồi patch bằng `fseek` ngược, nên định dạng trên đĩa không đổi.

## Bất biến an toàn

Round-trip luôn bit-exact, và CRC32 của toàn stream được kiểm trước khi coi là thành công. Test corruption quét mọi vị trí byte trong file nén và giữ đúng một quy tắc: **không bao giờ thoát mã 0 với output sai**. Byte hỏng rơi vào ô bảng Huffman không dùng đến thì output vẫn đúng và chấp nhận là hợp lệ; mọi trường hợp khác phải bị từ chối và file output bị xóa.

## Lộ trình tiếp theo (chưa làm, tránh YAGNI)

Lazy matching cho lz · cột timestamp int64 riêng cho ts · codec `vid` spatial prediction kiểu FFV1 cho video raw · bindings Python · fuzzing (afl/libFuzzer) bắt buộc trước khi nhận input không tin cậy.
