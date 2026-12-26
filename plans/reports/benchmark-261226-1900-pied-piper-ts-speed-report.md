# `ts` nén bảng nhanh hơn khoảng rưỡi, cỡ giữ nguyên

Ngày: 2026-12-26. Số từng bảng: [CSV](benchmark-261226-ts-speed.csv). Tiếp theo [báo cáo đoán chéo](benchmark-261226-1500-pied-piper-ts-join-report.md), phần "Cái giá".

## Kết quả

| Một luồng, bỏ tự kiểm | Nén trước | Nén nay | Giải trước | Giải nay | Cỡ, byte |
|---|---:|---:|---:|---:|---:|
| 12 bảng gốc, 398 MB | 20,4 MB/s | **30,4** (+49%) | 98 | 99 | 26.559.942 → 26.559.711 |
| Tập A, 9 bảng, dùng để chỉnh | 21,2 MB/s | **28,3** (+33%) | 114 | 115 | 2.163.955, không đổi |
| Tập B, 9 bảng nhỏ | 8,4 MB/s | **10,4** (+24%) | 64 | 62 | 938.333 → 938.318 |

- **Không bảng nào lớn thêm đáng kể:** nhiều nhất là 95 byte (nso-loads-1min, 0,01%).
- **Chưa bằng tốc độ trước khi có đoán chéo.** Tập A khi đó là 47 MB/s, nay còn chậm hơn khoảng 40%.
- **Bảng nhỏ vẫn chậm.** File vài chục KB chỉ đạt 2–5 MB/s, vì việc tìm quy luật của cột tốn gần như nhau dù cột ngắn hay dài.
- **Bộ giải không đổi.** Chênh lệch ở hai cột "Giải" là sai số đo.

## Đã làm gì

1. **Tìm lưới của cột một lần.** Trước đây cách "tự nó" và cách "có cột khác giúp" mỗi cách làm lại từ đầu.
2. **Không ghi thử cách chắc chắn thua.** Khi ước lượng cho thấy cột khác giúp được trên 3%, bỏ qua lần ghi "tự nó". Trên tập A, mọi cột được ước lượng lợi từ 2% trở lên (59 cột) đều nhỏ hơn thật, ít nhất 1,4%. Vẫn ghi cả hai khi cột dùng danh sách bước, vì ước lượng không biết đến danh sách. `-x` không dùng đường tắt này.
3. **Bớt tính thừa:** chỉ tính hàng cần dùng của ma trận tương quan, chỉ sắp xếp những bước gặp nhiều lần, bỏ sớm các cặp cột vô vọng, dò số cột không tính lại cùng một giá trị.
4. **Thử định dạng v1 bằng một mẫu, chỉ lấy mẫu thứ hai khi có cơ hội.** Trên 235 cột dài của tập A, nó không thắng lần nào; vẫn giữ làm lưới an toàn.

## Đã thử và bỏ: tìm trọng số trên 2.048 hàng

| | 4.096 hàng (đang dùng) | 2.048 hàng |
|---|---:|---:|
| Tập A, cỡ | không đổi | −0,04% |
| 12 bảng gốc, cỡ | không đổi | **+0,20%** |
| pv9068-environment | 1.511.984 | 1.544.561 (+2,1%) |

Bản 2.048 hàng nén nhanh hơn khoảng 9–12%. Nó trông vô hại trên tập A, và phần lớn thêm chỉ lộ ra ở 12 bảng gốc. Chủ dự án đã chọn quay lại 4.096, là giá trị có từ trước.

Vì quyết định này dựa vào 12 bảng gốc, chúng không còn là phép kiểm độc lập cho riêng thông số này. Các phần khác của mã không được chỉnh theo chúng.

## Tương thích

Định dạng không đổi: `pp` bản trước giải được archive mới, và ngược lại. Archive của cùng một file có thể khác vài byte so với bản trước. `-x` cũng vậy: tổng 12 bảng chênh 427 byte trên 24,8 MB.

## Kiểm chứng

| Việc | Kết quả |
|---|---|
| Khôi phục | cả 30 bảng đúng từng bit |
| Bộ test | cả 5 bộ (122 test) và `test-fuzz` đều đạt; ba bộ `ts`, `csv`, `roundtrip` đạt cả dưới ASan và UBSan |
| ThreadSanitizer | nén và giải 4 luồng, 4 bảng: không cảnh báo |
| Fuzz theo độ phủ | 2 phút × 3 bộ: không lỗi |
| Hash đã công bố | 254 archive không đổi |
| Trình biên dịch và số luồng | gcc một luồng và clang ba luồng cho archive trùng nhau trên 9 bảng tập A |

Tốc độ là lần tốt nhất trong 7 lượt (tập A), 5 lượt (tập B) và 3 lượt (12 bảng gốc), bản trước và bản nay chạy xen kẽ trên cùng máy ảo 4 nhân.
