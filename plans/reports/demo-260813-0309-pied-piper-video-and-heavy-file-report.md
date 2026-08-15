# Báo cáo vòng 2: pied-piper trên video và file GB-scale

Ngày: 2026-08-13 · Trạng thái: **mọi gate pass** · Mã nguồn `tools/pied-piper/` · Docs `docs/pied-piper-compressor.md`

## Kết quả so với gate đã chốt ở Inquiry Charter

| Gate | Kết quả | Bằng chứng |
|---|---|---|
| Nén/giải file ≥4GB, RSS đỉnh <500MB | **PASS** ts 36MB, lz 125MB, giải nén 12–24MB | `make test-heavy` |
| Round-trip bit-exact ở GB-scale | **PASS** 4.096.000.000 byte, CRC verified, cả 2 codec | `tests/test-heavy.sh` |
| MP4 ratio ≥0.99x (không nở) | **PASS** 1.002x, đúng bằng gzip và zstd | `bench/results.json` |
| Y4M raw ratio >1.3x | **PASS** 23.46x và 2030.64x | benchmark |
| Throughput không tụt >20% sau streaming | **PASS** tăng (lz 64MB: 942 MB/s) | đo trực tiếp |
| Ranh giới trung thực vào docs | **PASS** mục 1 của §Ranh giới nói thẳng pp không nén được MP4 | docs |

## Bất biến streaming: bằng chứng chính

| File | RSS nén (ts) | RSS nén (lz) | RSS giải nén |
|---|---:|---:|---:|
| 64 MB | 33 MB | 120 MB | 12 MB |
| 4 GB | 36 MB | 125 MB | 12–24 MB |

File gấp 64 lần, RAM gần như không đổi. Bản trước đọc cả file vào RAM nên 4GB sẽ cần ~8GB. Kiến trúc mới chảy theo wave `nthreads` block, bảng size ghi placeholder rồi patch bằng seek ngược, giữ nguyên định dạng PPMO v1 trên đĩa.

## Video: hai câu hỏi khác nhau, không được gộp

| Corpus | Loại | pp | gzip | zstd -3 |
|---|---|---:|---:|---:|
| video-testsrc2.mp4 | **ĐÃ NÉN** H.264 | 1.002x | 1.002x | 1.002x |
| video-testsrc2.y4m | **RAW** yuv420p | **23.46x** | 21.50x | 24.75x |
| video-smptebars.y4m | **RAW** yuv420p | **2030.64x** | 174.87x | 1632.50x |

Con số 1.002x trên MP4 là kết quả đúng chứ không phải thất bại. Dữ liệu đó là đầu ra của một entropy coder, gần như không phân biệt được với nhiễu; gzip và zstd cho y hệt. Đây chính xác là chỗ Pied Piper trong phim gian lận: demo "132GB → 24GB video 3D" mà không nói input đã nén hay chưa. Corpus tách hai loại này ra và ghi nhãn trong `MANIFEST.json` để không ai trích dẫn nhầm.

## Ba iteration cải tiến, mỗi vòng do đo đạc dẫn đường

**Vòng 4, streaming.** Đọc cả file vào RAM là lỗi kiến trúc đã biết. Thay bằng wave streaming, thêm scratch per-thread cấp phát một lần thay vì malloc mỗi block. RSS trở thành hằng số; lz 64MB nhanh hơn (942 MB/s).

**Vòng 5, mã hóa length/distance.** Y4M raw phơi ra điểm yếu thật: pp 13.6x trong khi gzip 21.5x. Nguyên nhân đo được là offset 16-bit thô (16 bit cho mỗi match bất kể gần xa) và match tối đa 130 byte. Thay bằng sơ đồ kiểu deflate: 64 length code (4–65538) và 44 distance code (tới 4M), cả hai đều entropy-coded, mỗi bảng Huffman riêng. Kết quả lan sang cả dữ liệu tổng quát: text 3.06x → 4.20x, sqlite 3.64x → 4.18x.

Trong vòng này bắt được một bug thật: bảng length code ban đầu chỉ phủ tới 515 byte nhưng `MAX_MATCH` đặt 65538, làm tràn trường extra bits có độ rộng cố định. Sửa bằng cách nới bảng và tính cap trực tiếp từ chính bảng thay vì hằng số rời.

**Vòng 6, chẩn đoán chain pollution.** smptebars vẫn chỉ 85.9x trong khi zstd 1632x. Kiểm chứng bằng cách nén *một* block 1MB đơn lẻ: pp 83.3x vs gzip 171.8x, chứng tỏ khoảng cách nằm ở codec chứ không phải block độc lập. Đo cấu trúc lặp của dữ liệu: khoảng cách lặp áp đảo là 640 byte (một hàng ảnh) với match trung bình ~3900 byte. Nhưng encoder chỉ tìm được match trung bình 104 byte.

Nguyên nhân: trong một vệt màu rộng ~91 byte, mọi vị trí có cùng hash 4-byte, nên hash chain đi lùi 1, 2, 3... và cạn `MAX_CHAIN=64` trước khi chạm được distance 640. Sweep tham số xác nhận:

| MAX_CHAIN | smptebars | testsrc2 | text | thời gian |
|---:|---:|---:|---:|---:|
| 64 | 85.9x | 19.73x | 4.174x | 0.54s |
| **128** | **2016.7x** | 23.42x | 4.197x | 0.44s |
| 256 | 2030.6x | 23.46x | 4.208x | 0.43s |
| 1024 | 2091.0x | 23.48x | 4.215x | 0.44s |

Từ 64 lên 128 làm ratio nhảy 23 lần và còn *nhanh hơn*, vì match dài nghĩa là ít token hơn. Chốt 256.

Hồi quy kèm theo: chain dài đi bộ vô ích trên dữ liệu ngẫu nhiên, noise tụt còn 34 MB/s (Weissman 0.926, thua gzip). Thêm chain thích ứng lấy mẫu tỷ lệ match mỗi 8192 vị trí và hạ xuống chain ngắn khi không tìm thấy gì: noise lên 60 MB/s, các trường hợp tốt không đổi.

## Một test bị sửa vì nó assert sai bất biến

Test corruption cũ lật một byte ở giữa file nén rồi đòi decoder phải từ chối. Sau khi codec mạnh lên, `repeat.txt` 900.000 byte nén còn **283 byte**, nên byte giữa file rơi vào ô bảng Huffman của ký hiệu không dùng đến, output vẫn bit-exact và chấp nhận là **đúng**.

Bất biến thật không phải "mọi bit lật đều bị từ chối" mà là **không bao giờ thoát mã 0 với output sai**. Test mới quét toàn bộ vị trí byte trong file nén và giữ đúng quy tắc đó.

## Số liệu đầy đủ

| Corpus | Loại | pp ratio | gzip | zstd -3 | pp MB/s | pp Weissman |
|---|---|---:|---:|---:|---:|---:|
| pv-power.f64 | telemetry synthetic | **10.02x** | 4.90x | 4.39x | 1524 | **6.55** |
| battery-soc.f64 | telemetry synthetic | **60.44x** | 27.87x | 33.27x | 1343 | **4.95** |
| grid-freq.f64 | telemetry synthetic | **20.29x** | 9.95x | 7.61x | 1283 | **5.03** |
| noise-worstcase.f64 | adversarial | 1.10x | 1.06x | 1.06x | 431 | 2.54 |
| video-smptebars.y4m | RAW video | **2030.64x** | 174.87x | 1632.50x | 5042 | **20.47** |
| video-testsrc2.y4m | RAW video | **23.46x** | 21.50x | 24.75x | 2366 | 1.66 |
| reports-text.dat | thật, markdown | **4.20x** | 3.14x | 3.98x | 54 | 1.36 |
| sqlite-db.dat | thật, binary | **4.18x** | 3.89x | 4.28x | 45 | 0.95 |
| video-testsrc2.mp4 | ĐÃ NÉN H.264 | 1.002x | 1.002x | 1.002x | 40 | 0.85 |

## Điểm yếu còn lại, nói thẳng

pp(lz) chậm hơn gzip trên dữ liệu không nén được (60 vs 47 MB/s là sau khi vá; vẫn không nhanh). Trên `sqlite-db.dat` Weissman 0.95 nghĩa là thua gzip khi tính cả tốc độ, dù ratio tốt hơn. Corpus telemetry vẫn là synthetic có nhãn, chưa có dữ liệu sản xuất. Chưa chạy fuzzing nên không được nhận input không tin cậy.

## Chạy lại

```bash
cd tools/pied-piper && make demo && make test-heavy
```

## Câu hỏi chưa giải quyết

1. **Dữ liệu thật vẫn là khoảng trống lớn nhất.** Anh chưa có file telemetry SCADA/BMS. Có thể lấy từ một inverter/BMS bất kỳ đang chạy, hoặc export CSV từ hệ thống giám sát của khách hàng thử nghiệm không?
2. Có nên công bố song song Weissman với baseline zstd -3 bên cạnh gzip -6? Số sẽ thấp hơn nhưng khó bị chê là chọn baseline yếu.
3. Codec `vid` riêng cho video raw (spatial prediction kiểu FFV1) có đáng làm không, hay video chỉ là bài test và trọng tâm sản phẩm vẫn là telemetry?
4. Fuzzing bắt buộc trước production, chưa chạy. Ưu tiên trước hay sau bindings Python?
