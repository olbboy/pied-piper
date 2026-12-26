# Bài toán đang mở

Mỗi mục ghi điều đã đo được và mốc cần vượt, để biết khi nào là xong. Thứ tự theo giá trị ước lượng, không phải lịch phát hành.

## 1. PNG và ảnh không mất dữ liệu

**Đã biết:** `pp -k zip` giảm 31–52% trên 4 ảnh PNG, nhưng chỉ dùng mô hình byte biết độ dài hàng.

**Mốc:** mô hình riêng cho điểm ảnh, nhỏ hơn WebP lossless cùng nội dung mà vẫn dựng lại đúng file PNG.

## 2. Zip và docx thật

**Đã biết:** từ 26/12/2026, 84 file văn phòng thật giữ riêng để kiểm giảm 58,49%, so với 48,10% của preflate + Lepton + `zpaq -m5` ([báo cáo](plans/reports/benchmark-261226-1100-pied-piper-office-report.md)). Phần đoán sai của 7-Zip còn 1–2% cỡ luồng. Cả hai mốc cũ đều đạt; archive docx 7,5 MB từng thất bại thì chưa đo được vì không có file. Mọi file đo đều từ một nguồn (Apache POI).

**Đã sửa:** file duy nhất từng thua, một pptx nhiều ảnh chụp màn hình, nay còn 37.000 byte so với 62.108 của đối thủ ([báo cáo](plans/reports/benchmark-261226-1400-pied-piper-jumps-report.md)). Cả 84 file giảm 59,06%, và `pp` nhỏ hơn đối thủ ở mọi file.

**Mốc:** đo trên file từ một nguồn khác POI, và nhanh gấp đôi mà không lớn thêm quá 0,5%.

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

## 8. Cảm biến: tốc độ và phần còn thua

**Đã biết:** từ 26/12/2026, `ts` nén từng cột nhỏ hơn Pcodec mức 8: 17,5% trên 12 bảng gốc và 4,1% trên 9 bảng giữ riêng để kiểm ([báo cáo](plans/reports/benchmark-261226-0400-pied-piper-ts-grid-report.md)). Cả bảng trong một file, có đoán chéo giữa các cột, thì nhỏ hơn 29,7% và 5,1% ([báo cáo](plans/reports/benchmark-261226-1500-pied-piper-ts-join-report.md)). Nó giải chậm hơn khoảng 15 lần, thua ở hai bảng (nso-mast-20hz +0,6%, wearable-bvp +10,7%), và bỏ sót một bảng khi dò số cột (pv2107-meter, +7,1%).

**Mốc:** không thua Pcodec mức 8 ở bảng nào, đo trên dữ liệu chưa dùng để chỉnh. Mốc xa hơn là OpenZL có huấn luyện: nay lớn hơn `ts` 14,8% trên 10 bảng nó chạy được, nhưng vẫn nhỏ hơn ở pv2105-inverter và pv2107-meter (với `-x` thì chỉ còn ở pv2105-inverter), và giải nhanh hơn nhiều. Cách làm: [ba giai đoạn; xong giai đoạn 1 và 2, giai đoạn 2 trượt một mốc, giai đoạn 3 đã thử và bỏ](plans/plan-261225-ts-three-stages.md).

## 9. Việc nhỏ hơn

- `vid`: bù chuyển động một phần tư pixel, khối nhỏ hơn 16×16
- `ts`: đường riêng cho cột timestamp int64
- Bindings Python

## Đã xong

- **`ts` nén bảng nhanh thêm 1,5 lần** (27/12/2026): 30,5 → 47,3 MB/s một luồng trên 12 bảng gốc, archive gần như giống hệt từng byte ([báo cáo](plans/reports/benchmark-261227-0245-pied-piper-ts-speed-2-report.md)).
- **Giải `-x` của bảng cảm biến nhanh gấp 3** (27/12/2026): 2,4 → 7,1 MB/s với 4 luồng trên 12 bảng gốc, archive không đổi một byte. Với một luồng chỉ khoảng 1,3 lần. Còn mở: một luồng bị chặn bởi thời gian chờ bộ nhớ, muốn nhanh hơn nữa phải đổi định dạng ([báo cáo](plans/reports/benchmark-261227-0030-pied-piper-ts-x-restore-report.md)).
- **`-x` trộn ngữ cảnh trên lưới của cột** (26/12/2026): bảng cảm biến nhỏ thêm 4,3% trên 12 bảng gốc và 1,2% trên 9 bảng giữ riêng để kiểm. Đổi lại, giải `-x` chậm đi một phần ba tính chung, và có bảng chậm hơn 20 lần ([báo cáo](plans/reports/benchmark-261226-2330-pied-piper-ts-mix-report.md)).
- **`ts` nén bảng nhanh hơn** (26/12/2026): 20,4 → 30,4 MB/s một luồng trên 12 bảng cảm biến thật, cỡ giữ nguyên ([báo cáo](plans/reports/benchmark-261226-1900-pied-piper-ts-speed-report.md)).
- **`-x` không còn thua chế độ thường ở `ts`** (26/12/2026): cột dài được thử thêm cách chia đoạn; 12 bảng cảm biến với `-x` nhỏ thêm 0,67% ([báo cáo](plans/reports/benchmark-261226-1700-pied-piper-ts-parts-report.md)).
- **`ts` đoán chéo giữa các cột** (26/12/2026): 12 bảng cảm biến thật nhỏ thêm 14,8%. Trượt mốc trên tập kiểm (1,0%, đòi 2%), giữ lại theo quyết định của chủ dự án. Còn mở: nén 12 bảng này còn chậm hơn trước 37% ([báo cáo](plans/reports/benchmark-261226-1500-pied-piper-ts-join-report.md)).
- **`ts` tách bảng ra cột** (26/12/2026): file gộp cả bảng nhỏ đi 2,6 lần trên 12 bảng cảm biến thật, bằng nén từng cột ([báo cáo](plans/reports/benchmark-261226-0600-pied-piper-ts-table-report.md)).
- **`ts` tìm lưới của cột** (26/12/2026): nhỏ hơn trước 28% trên 12 bảng cảm biến thật, và từ thua Pcodec thành nhỏ hơn nó ([báo cáo](plans/reports/benchmark-261226-0400-pied-piper-ts-grid-report.md)).
- **CSV theo cột** (25/12/2026): `-x` nhỏ hơn trước 31% trên 9 file cảm biến thật, 238 MB, và nhỏ hơn `xz` 53% ([báo cáo](plans/reports/benchmark-261225-2100-pied-piper-csv-codec-report.md)). Còn mở: tốc độ, hiện 0,2–1 MB/s.
- **JPEG** (25/12/2026): giảm 22,19% trên 54 ảnh của mốc, Lepton 18,30%. Tốc độ 0,21 MB/s, Lepton 8 MB/s.

## Đã thử và bỏ

Trước khi bắt đầu, xin xem [docs/pied-piper-compressor.md](docs/pied-piper-compressor.md) và mục 8 của [báo cáo gần nhất](plans/reports/benchmark-261225-1130-pied-piper-context-mixing-mp3-verify-report.md). Nhiều ý tưởng nghe hợp lý đã được đo và không có lãi.

- **SSM siêu nhỏ trong `-x`** (26/12/2026): chỉ thêm khoảng 0,2% trên tập dữ liệu dùng để chỉnh, mốc là 2%, và chỉ hoà với các bộ đoán thông thường cùng chi phí ([báo cáo](plans/reports/research-261226-2200-pied-piper-ts-ssm-report.md)).
