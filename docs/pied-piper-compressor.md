# pied-piper: bộ nén lossless middle-out block-parallel (C99)

Vị trí: `tools/pied-piper/`. Build `make`, test `make test`, test file nặng `make test-heavy`, demo trọn gói `make demo`.

## Sản phẩm là gì

CLI `pp` nén/giải nén lossless, viết bằng C99 thuần (~1.400 dòng, không phụ thuộc thư viện ngoài), hai codec:

| Codec | Dữ liệu mục tiêu | Kỹ thuật |
|---|---|---|
| `ts` | Chuỗi float64 time-series (telemetry BESS/EMS/SCADA) | Decimal detection → scale int64 → delta hoặc delta-of-delta (chọn theo bit cost đo được) → zigzag → Huffman residual hoặc bucket varint (chọn theo cost); fallback XOR kiểu Gorilla cho dữ liệu không decimal |
| `lz` | Byte tổng quát (text, binary) | LZSS hash-chain thích ứng + mã hóa entropy cả length lẫn distance kiểu deflate (length 4–65538, distance tới 4M, hai bảng canonical Huffman/block); fallback raw block cho dữ liệu không nén được |
| `vid` | Video raw planar (Y4M hoặc raw YUV không header) | Mỗi frame chọn một trong ba chế độ theo bit cost đo được: dự đoán MED (LOCO-I/JPEG-LS), sai phân temporal, hoặc bù chuyển động 16×16; residual mã hóa qua 8 context với zero-run |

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

### Dữ liệu tổng quát (codec lz)

| Corpus | Loại | pp ratio | gzip | zstd -3 | pp Weissman |
|---|---|---:|---:|---:|---:|
| reports-text.dat | thật (repo này), markdown | **4.20x** | 3.14x | 3.98x | 1.36 |
| sqlite-db.dat | thật (repo này), binary | **4.18x** | 3.89x | 4.28x | 0.95 |

## Video: codec `vid` với spatial predictor

Chạy `make demo-video` để tái lập. So với FFV1 và x264-lossless, tức những công cụ người ta thực sự dùng cho video raw:

| Nội dung (640×480 yuv420p, 5s) | pp -k vid | pp -k lz | FFV1 | x264 -qp 0 |
|---|---:|---:|---:|---:|
| Cảnh tĩnh, vùng chuyển động nhỏ | **319.10x** | 294.95x | 126.10x | 320.96x |
| Chi tiết dày kiểu ảnh chụp | 3.23x | 2.58x | **3.64x** | **5.32x** |
| Chi tiết + nhiễu cảm biến | 1.48x | 1.31x | **1.54x** | 1.53x |
| MP4 H.264 đã nén | không áp dụng | 1.00x | không áp dụng | không áp dụng |

Vị trí trung thực: ngang x264 và hơn FFV1 khoảng 2.5 lần trên cảnh tĩnh, thua FFV1 khoảng 10% trên ảnh chụp và 4% trên nhiễu, nhưng chạy nhanh hơn (0.11–0.14s so với 0.20–0.21s của FFV1). Để lưu trữ phim ảnh chụp thì FFV1 và x264 vẫn là lựa chọn đúng. `pp` có chỗ đứng khi khung hình phẳng hoặc tĩnh, hoặc khi cần thông lượng song song và truy cập ngẫu nhiên vào giữa file.

### Codec làm gì

Mỗi frame chọn một trong hai chế độ theo bit cost đo được. **SPATIAL** dùng predictor MED của JPEG-LS và FFV1: lấy `a` trái, `b` trên, `c` chéo trên-trái, nếu `c ≥ max(a,b)` thì đoán `min(a,b)`, nếu `c ≤ min(a,b)` thì đoán `max(a,b)`, còn lại đoán `a+b-c`. **TEMPORAL** lấy sai phân với frame trước **trong cùng block**, không bao giờ vượt ranh giới block, nên tính độc lập của block được giữ nguyên. **MOTION** chia frame thành macroblock 16×16, mỗi block tìm vector chuyển động riêng trong frame trước (tầm ±16 pixel, log search từ vector của block trái và trên), rồi lấy sai phân theo vector đó. Sai phân temporal chỉ đúng khi cảnh đứng yên; lia máy hoặc vật thể di chuyển làm nó vô dụng, và đó là phần lớn khoảng cách với x264. Trên footage thật, thêm MOTION đưa tỷ lệ từ 11.64x lên 13.53x.

Vector được mã hóa bằng hiệu với block bên trái rồi zigzag qua một bảng Huffman 256 ký hiệu dùng chung. Các block cạnh nhau trong footage thật di chuyển cùng hướng nên hiệu đó dồn hết về 0. Chroma dùng chung vector, chia đôi trên trục nào bị subsample.

Quyết định chế độ dựa trên **ước lượng entropy thật** của từng ứng viên: entropy order-0 của các literal cộng chi phí zero-run, chứ không phải tổng độ lớn residual. Khác biệt này quan trọng: dùng tổng độ lớn, bộ chọn lấy MOTION trên nội dung phẳng và gradient nơi kết quả mã hóa thực tế lại tệ hơn. Tìm kiếm chuyển động là bước đắt nhất nên nó bị bỏ qua khi frame đã mã hóa rẻ sẵn.

Residual sau đó được mã hóa qua **8 context**, mỗi context một bảng Huffman riêng. Context tính từ hai residual láng giềng đã mã hóa chứ không phải từ pixel. Đo trên nội dung chi tiết dày: không context tốn 2.20 bit/pixel, context từ pixel còn 1.55, context từ residual còn 1.58. Chênh lệch 0.03 bit là cái giá rẻ để decoder chọn được bảng chỉ từ dữ liệu nó đã giải mã, không cần đan xen việc dựng lại pixel.

**Zero-run** là chi tiết riêng biệt nhưng quan trọng: một ký hiệu Huffman tốn tối thiểu 1 bit, nên nếu không có mã run thì một frame tĩnh vẫn tốn 1 bit/pixel, tức 57 KB cho mỗi frame 640×480 dù nó rỗng hoàn toàn.

Cuối cùng, **mỗi block còn được nén thử bằng `lz` và bên nào nhỏ hơn thì thắng**, ghi trong byte type của block. Dự đoán và so khớp giỏi hai thứ trái ngược nhau, và vì block vốn đã độc lập nên lựa chọn có thể làm theo từng block mà không tốn gì lúc giải nén. Kết quả trên cảnh tĩnh (319x) cao hơn cả hai codec chạy riêng (295x và 225x) chính vì các block chọn khác nhau.

Ứng viên `lz` chỉ được cấp bộ đệm khi block đúng một frame, tức khi temporal không khả dụng, và chỉ chạy khi bản dự đoán đã nhỏ hơn 1/64 đầu vào. Lý do: trên video nhiều frame, temporal đã thay thế hoàn toàn vai trò của `lz`. Đo trên 5,21 GB footage thật, tắt hẳn ứng viên đó cho kích thước giống hệt (chênh 0,005%) nhưng nhanh hơn 28 lần và tốn RAM ít hơn 3 lần.

Kích thước block tính theo **số frame** (mặc định 10), không theo byte. Bản đầu đặt ngưỡng 2 MB nên ở 1080p (frame 3,1 MB) mỗi block chỉ chứa một frame và temporal bị vô hiệu hóa hoàn toàn; lỗi này chỉ lộ ra khi test trên video thật độ phân giải thật. Ngân sách RAM cho wave giới hạn 768 MB, khi vượt thì giảm số block chạy song song chứ không rút ngắn GOP, vì throughput là thứ rẻ hơn để đánh đổi.

### Cơ chế, đo trên frame đầu mỗi clip

| Nội dung | Match TB của LZ | bit/pixel nếu dùng LZ | bit/pixel nếu dùng dự đoán |
|---|---:|---:|---:|
| Cảnh tĩnh | 606.7 B | 0.05 | 0.03 |
| Chi tiết dày | 8.3 B | 3.83 | 2.02 |
| Nhiễu cảm biến | 6.0 B | 6.37 | 5.30 |

LZ trả một khoản cố định khoảng 28 bit cho mỗi match token. Khi match dài hàng trăm byte, khoản đó gần như miễn phí. Khi chi tiết tự nhiên kéo match trung bình xuống 8 byte, token tốn gần bằng chính lượng dữ liệu nó thay thế, và predictor thắng vì nó không cần lặp y hệt.

### Định dạng đầu vào

Y4M tự mô tả nên chỉ cần `pp c -k vid in.y4m out.pp`. Video raw không header, dạng mà cảm biến và card capture thường xuất ra, dùng `-g`:

```bash
pp c -g 1920x1080 raw.yuv out.pp        # mặc định 420
pp c -g 640x480:422 raw.yuv out.pp      # 420 | 422 | 444 | mono
```

Header Y4M và các marker `FRAME\n` được lưu trong meta section của container rồi tái tạo lúc giải nén, nên chúng không tốn byte nào trên mỗi frame. Marker có tham số thì codec từ chối và nói rõ, thay vì đoán.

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
│   ├── test-roundtrip.sh   # 23 test: edge case, mọi chroma, corruption sweep
│   └── test-heavy.sh       # 4GB round-trip + trần RSS
└── bench/
    ├── gen_corpus.py       # corpus telemetry + dữ liệu thật, có manifest
    ├── gen_video_corpus.sh # corpus video qua ffmpeg (raw y4m + mp4 đã nén)
    ├── demo-video.sh       # pp vs FFV1 vs x264 trên 3 lớp nội dung
    ├── benchmark.py        # ratio/throughput/Weissman vs gzip/zstd/lz4
    └── demo.sh             # demo một lệnh
```

## Định dạng container PPMO v1

Header 32 byte (magic, version, codec, orig_size, crc32, block_bytes, nblocks, tail_len) + `u32 meta_len` và meta bytes (rỗng với ts/lz, chứa geometry và header Y4M với vid) + bảng `u32 comp_size[nblocks]` + payload các block + tail raw (phần dư <8 byte của ts). Bảng size chính là chỉ mục random-access. Khi nén streaming, bảng được ghi placeholder rồi patch bằng `fseek` ngược, nên định dạng trên đĩa không đổi.

## Bất biến an toàn

Round-trip luôn bit-exact, và CRC32 của toàn stream được kiểm trước khi coi là thành công. Test corruption quét mọi vị trí byte trong file nén và giữ đúng một quy tắc: **không bao giờ thoát mã 0 với output sai**. Byte hỏng rơi vào ô bảng Huffman không dùng đến thì output vẫn đúng và chấp nhận là hợp lệ; mọi trường hợp khác phải bị từ chối và file output bị xóa.

## Lộ trình tiếp theo (chưa làm, tránh YAGNI)

Range coder thay Huffman cho `vid` (Huffman chặn dưới ở 1 bit/ký hiệu, đây là phần lớn khoảng cách còn lại với FFV1) · lazy matching cho lz · cột timestamp int64 riêng cho ts · bindings Python · fuzzing (afl/libFuzzer) bắt buộc trước khi nhận input không tin cậy.
