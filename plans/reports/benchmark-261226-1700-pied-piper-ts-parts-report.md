# `-x` không còn lớn hơn chế độ thường với `ts`

Ngày: 2026-12-26. Số từng bảng: [CSV](benchmark-261226-ts-parts.csv). Tiếp theo [báo cáo đoán chéo](benchmark-261226-1500-pied-piper-ts-join-report.md).

## Kết quả

Trước đây `-x` nén bảng `pv2107-electrical` to hơn chế độ thường 0,4%. Nay cả 21 bảng (9 của tập A và 12 bảng gốc) đều nhỏ hơn, riêng `nab-phong-nhiet` lớn hơn 2 byte do phần đầu file.

| Byte | Chế độ thường | `-x` trước | `-x` nay |
|---|---:|---:|---:|
| pv2107-electrical | 7.591.464 | 7.619.237 | **7.525.960** |
| gia-toc-4-vi-tri (tập A) | 1.068.800 | 1.078.046 | **1.067.359** |
| 12 bảng gốc, tổng | 26.559.942 | 24.930.014 | **24.762.881** (−0,67%) |
| Tập A, tổng | 2.163.955 | 2.153.448 | **2.142.761** (−0,50%) |

File một cột cũng từng bị: 5 trong 14 cột của gia-toc-4-vi-tri ra to hơn chế độ thường, nhiều nhất 1,2%. Nay chênh nhiều nhất 1 byte.

## Nguyên nhân

Block `-x` có 524.288 số mỗi cột, block thường 65.536. Block dài hợp với mô hình `tsx`, vì nó vừa chạy vừa học. Các phương pháp nhanh thì tìm một bộ thông số cho cả block, nên block dài gấp tám làm chúng kém đi. Khi phương pháp nhanh là cách tốt nhất cho một cột, `-x` thua chính chế độ thường.

Dùng block ngắn cho `-x` không phải lời giải: gia-toc-4-vi-tri hết thua, nhưng dong-ho-gia-toc lại lớn thêm 0,5%.

## Cách sửa

Giữ block dài. Mỗi cột dài hơn 65.536 số được thử thêm một cách: chia đoạn 65.536 số, mỗi đoạn nén đúng như chế độ thường, kể cả đoán chéo. Cách nào nhỏ nhất thì giữ.

Cam kết này có một ngoại lệ lý thuyết: bảng hơn 64 cột ở chế độ thường dùng block ngắn hơn 65.536 hàng, nên hai bên không chia đoạn trùng nhau. Chưa thấy bảng nào thua vì vậy.

## Dữ liệu dùng để tìm và để kiểm

Nguyên nhân được tìm và sửa trên tập A. 12 bảng gốc chỉ đo một lần, sau khi chốt mã. Tập B không đổi: mọi bảng đều ngắn hơn 65.536 hàng nên không đi vào phần mã mới.

## Tương thích

- Chế độ thường cho archive giống hệt trước.
- Archive `-x` dùng cách mới (mã 11) cần `pp` mới; bản cũ báo block hỏng. Archive cũ vẫn giải được.

## Kiểm chứng

| Việc | Kết quả |
|---|---|
| Khôi phục | cả 21 bảng đúng từng bit |
| Test mới | bản cũ trượt (140.468 byte so với 108.822 ở chế độ thường), bản mới đạt (108.635) |
| Bộ test | cả 5 bộ và `test-fuzz` đều đạt; bộ `ts` đạt cả dưới ASan và UBSan |
| Archive bị phá | thêm 48 archive dạng mới, không cái nào cho output sai |
| Fuzz theo độ phủ | 6 phút × 3 bộ, có mẫu dạng mới: không lỗi |
| Hash đã công bố | 254 archive không đổi |
| Tốc độ `-x` | không đổi: 6,1 giây cho một cột 1,1 MB, trước và sau |
