# Bài toán đang mở

Mỗi mục ghi điều đã đo được và mốc cần vượt, để biết khi nào là xong. Thứ tự theo giá trị ước lượng, không phải lịch phát hành.

## 1. PNG và ảnh không mất dữ liệu

**Đã biết:** `pp -k zip` giảm 31–52% trên 4 ảnh PNG, nhưng chỉ dùng mô hình byte biết độ dài hàng.

**Mốc:** mô hình riêng cho điểm ảnh, nhỏ hơn WebP lossless cùng nội dung mà vẫn dựng lại đúng file PNG.

## 2. Zip và docx thật

**Đã biết:** giảm 56,83% trên 8 file ([báo cáo](plans/reports/benchmark-261225-1600-pied-piper-jpeg-zip-fuzz-report.md)), nhưng chỉ có một docx trong corpus. Một docx thật đo riêng giảm 65,5%. 7-Zip và Zopfli tốn 6% cỡ luồng để ghi phần đoán sai, còn zlib chỉ vài byte.

**Mốc:** đo trên archive docx 7,5 MB từng thất bại và ít nhất 20 file văn phòng thật; phần đoán sai của 7-Zip dưới 4%.

## 3. Tốc độ của `-x` và `mp3`

**Đã biết:** 0,13–0,9 MB/s mỗi luồng (telemetry 1,6–6), giải chậm gần như nén.

**Mốc:** nhanh gấp đôi mà file không lớn thêm quá 0,5%, hoặc một mức trung gian giữa `lz` và `-x`.

## 4. An toàn với file lạ

**Đã biết:** `make fuzz` chạy libFuzzer trên cả bốn đường vào, trong CI chạy 4 phút mỗi lần push. Bốn lỗi có từ trước đã được tìm ra và sửa. File độc vẫn có thể bắt bộ giải chạy lâu.

**Mốc:** độ phủ đứng yên sau 24 giờ chạy liên tục, giới hạn được thời gian giải theo cỡ archive, và một người ngoài dự án kiểm lại.

## 5. Kiểm chứng trên máy khác

**Đã biết:** archive của `-x`, `mp3`, `jpg` và `zip` trùng hash giữa gcc và clang ở nhiều mức tối ưu, nhưng mới chỉ trên Linux x86-64.

**Mốc:** `make bench-max-check` báo `0 differ` trên ARM64, và thử được trên một máy big-endian.

## 6. Những file còn thua

| File | `pp` | Đối thủ | Ghi chú |
|---|---:|---:|---|
| Go Lucky (MP3) | 907.440 | **885.366** (dx-audio V2) | chưa rõ nguyên nhân |
| tsc.js, block 4 MB | 500.703 | **491.716** (`zpaq -m5`) | với `-b 16` thì 487.674 |
| cat-360p (video) | 414.481 | **412.876** (x264 veryslow) | |

Hai clip video ảnh trượt đều trong tập phát triển cũng còn thua x264.

## 7. Dữ liệu thật

**Đã biết:** cảm biến đã đo trên 12 bảng thật ([báo cáo](plans/reports/benchmark-261225-2000-pied-piper-real-sensor-data-report.md)), nhưng 8 bảng là điện mặt trời. Video mới có hai clip quay thật, và cả 15 file MP3 độc lập loại MPEG-1 đều do LAME tạo ra.

**Mốc:** có dữ liệu thật, tải lại được, cho mỗi loại. Ai có số đo từ nhà máy, máy rung hay thiết bị y tế chia sẻ được thì đây là đóng góp rất giá trị.

## 8. Cảm biến: bắt kịp Pcodec

**Đã biết:** trên dữ liệu thật, `ts` lớn hơn Pcodec mức 8 là 15% và thua 8 trên 12 bảng, vì cột có nhiễu làm tròn, cột quá 7 chữ số thập phân, cột rỗng, và bảng nhiều cột trong một file.

**Mốc:** `ts` nhỏ hơn Pcodec mức 8 trên tổng, đo trên dữ liệu khác với 12 bảng đã dùng để tìm lỗi; bảng gộp không lớn hơn nén từng cột quá 5%. Mốc xa hơn là OpenZL có huấn luyện: nhỏ hơn cả `pp -x` 7% trên 10 bảng, mà giải nhanh hơn khoảng 900 lần. Đề xuất cách làm: [ba giai đoạn](plans/plan-261225-ts-three-stages.md).

## 9. Việc nhỏ hơn

- `vid`: bù chuyển động một phần tư pixel, khối nhỏ hơn 16×16
- `ts`: đường riêng cho cột timestamp int64
- Bindings Python

## Đã xong

- **CSV theo cột** (25/12/2026): `-x` nhỏ hơn trước 31% trên 9 file cảm biến thật, 238 MB, và nhỏ hơn `xz` 53% ([báo cáo](plans/reports/benchmark-261225-2100-pied-piper-csv-codec-report.md)). Còn mở: tốc độ, hiện 0,2–1 MB/s.
- **JPEG** (25/12/2026): giảm 22,19% trên 54 ảnh của mốc, Lepton 18,30%. Tốc độ 0,21 MB/s, Lepton 8 MB/s.

## Đã thử và bỏ

Trước khi bắt đầu, xin xem [docs/pied-piper-compressor.md](docs/pied-piper-compressor.md) và mục 8 của [báo cáo gần nhất](plans/reports/benchmark-261225-1130-pied-piper-context-mixing-mp3-verify-report.md). Nhiều ý tưởng nghe hợp lý đã được đo và không có lãi.
