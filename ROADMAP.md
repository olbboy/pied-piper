# Bài toán đang mở

Mỗi mục ghi điều đã đo được và mốc cần vượt, để biết khi nào là xong. Thứ tự theo giá trị ước lượng, không phải lịch phát hành.

## 1. JPEG

**Đã biết:** trên 54 ảnh, `pp -k lz` giảm 2,87% còn Lepton giảm 18,30%. Cách làm giống codec MP3: tháo lớp Huffman, mô hình hoá hệ số, dựng lại đúng từng byte.

**Mốc:** nhỏ hơn Lepton trên cùng 54 ảnh, và ảnh hỏng hay dị dạng vẫn khôi phục đúng.

## 2. Deflate: zip, docx, jar, png

**Đã biết:** tái tạo đúng bộ encode gốc chỉ được 2/240 luồng, và giữ token rồi mã hoá lại chỉ đáng 1,010x. Đoán gần đúng rồi lưu phần sai thì có lãi: thử bằng `preflate-rs`, phần sửa sai chiếm 2–12% cỡ luồng deflate, lãi ròng từ 1,15x tới 2,8x tuỳ nguồn.

**Mốc:** có lãi trên archive docx 7,5 MB từng thất bại, tính cả khung zip.

## 3. Tốc độ của `-x` và `mp3`

**Đã biết:** 0,13–0,9 MB/s mỗi luồng (telemetry 1,6–6), giải chậm gần như nén.

**Mốc:** nhanh gấp đôi mà file không lớn thêm quá 0,5%, hoặc một mức trung gian giữa `lz` và `-x`.

## 4. An toàn với file lạ

**Đã biết:** `make test-fuzz` phá ngẫu nhiên 168 block mà không có lỗi ASan hay UBSan. Chưa có fuzz theo độ phủ, nên **chưa nên dùng `pp` để giải file từ nguồn không tin cậy**.

**Mốc:** chạy libFuzzer hoặc afl trên từng bộ giải cho tới khi độ phủ ngừng tăng, và đưa vào CI.

## 5. Kiểm chứng trên máy khác

**Đã biết:** archive của `-x` và `mp3` trùng hash giữa gcc và clang ở nhiều mức tối ưu, nhưng mới chỉ trên Linux x86-64.

**Mốc:** `make bench-max-check` báo `0 differ` trên ARM64, và thử được trên một máy big-endian.

## 6. Những file còn thua

| File | `pp` | Đối thủ | Ghi chú |
|---|---:|---:|---|
| Go Lucky (MP3) | 907.440 | **885.366** (dx-audio V2) | chưa rõ nguyên nhân |
| tsc.js, block 4 MB | 500.703 | **491.716** (`zpaq -m5`) | với `-b 16` thì 487.674 |
| cat-360p (video) | 414.481 | **412.876** (x264 veryslow) | |

Hai clip video ảnh trượt đều trong tập phát triển cũng còn thua x264.

## 7. Dữ liệu thật

**Đã biết:** telemetry hiện chỉ đo trên corpus tổng hợp, video mới có hai clip quay thật, và cả 15 file MP3 độc lập loại MPEG-1 đều do LAME tạo ra.

**Mốc:** có dữ liệu thật, tải lại được, cho mỗi loại. Ai có dữ liệu cảm biến chia sẻ được thì đây là đóng góp rất giá trị.

## 8. Việc nhỏ hơn

- `vid`: bù chuyển động một phần tư pixel, khối nhỏ hơn 16×16
- `ts`: đường riêng cho cột timestamp int64
- Bindings Python

## Đã thử và bỏ

Trước khi bắt đầu, xin xem [docs/pied-piper-compressor.md](docs/pied-piper-compressor.md) và mục 8 của [báo cáo gần nhất](plans/reports/benchmark-261225-1130-pied-piper-context-mixing-mp3-verify-report.md). Nhiều ý tưởng nghe hợp lý đã được đo và không có lãi.
