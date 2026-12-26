# `ts` nén bảng nhanh hơn khoảng rưỡi

Ngày: 2026-12-26. Số từng bảng: [CSV](benchmark-261226-ts-speed.csv). Tiếp theo [báo cáo đoán chéo](benchmark-261226-1500-pied-piper-ts-join-report.md), phần "Cái giá".

## Kết quả

Đoán chéo giữa các cột từng làm chế độ thường nén bảng chậm đi hơn một nửa. Nay lấy lại được khoảng 40% phần đã mất. Đổi lại, 12 bảng gốc lớn thêm 0,2%.

| Một luồng, bỏ tự kiểm | Nén trước | Nén nay | Giải trước | Giải nay | Cỡ |
|---|---:|---:|---:|---:|---:|
| Tập A, 9 bảng, dùng để chỉnh | 21,3 MB/s | **31,8** (+49%) | 117 | 116 | −0,04% |
| 12 bảng gốc, 398 MB | 19,7 MB/s | **33,4** (+70%) | 88 | 98 | **+0,20%** |
| Tập B, 9 bảng nhỏ | 8,4 MB/s | **11,2** (+33%) | 66 | 64 | +0,02% |

- **Chưa bằng tốc độ trước khi có đoán chéo:** tập A khi đó là 47 MB/s.
- **Bảng nhỏ vẫn chậm.** File vài chục KB chỉ đạt 2–5 MB/s, vì việc tìm quy luật của cột tốn gần như nhau dù cột ngắn hay dài.
- **Tốc độ giải không phải mục tiêu lần này.** Hai bảng giải nhanh hơn rõ (pv9068-environment, nso-loads-20hz) là vì bộ nén chọn cách đoán khác, không phải vì bộ giải nhanh lên.

## Bảng nào lớn lên

| Byte | Trước | Nay | |
|---|---:|---:|---:|
| pv9068-environment | 1.512.309 | 1.544.561 | **+2,13%** |
| nso-loads-20hz | 2.428.404 | 2.444.711 | +0,67% |
| pv9068-combiner | 4.063.407 | 4.087.222 | +0,59% |
| pv9068-meter | 899.575 | 903.472 | +0,43% |
| nso-mast-20hz | 6.519.852 | 6.525.638 | +0,09% |
| pv2107-electrical | 7.591.464 | **7.561.669** | −0,39% |
| Sáu bảng còn lại | 3.544.931 | 3.545.720 | +0,02% |
| **Tổng** | 26.559.942 | 26.612.993 | +0,20% |

Nguyên nhân: trọng số nay được tìm trên 2.048 hàng thay vì 4.096. Trên tập A, việc này làm tổng cỡ nhỏ đi một chút, nên phần lớn thêm chỉ lộ ra khi đo 12 bảng gốc.

**Có thể lấy lại phần lớn thêm này, nhưng cần chủ dự án quyết định.** Bản thử với 4.096 hàng:

| | 2.048 hàng (đang dùng) | 4.096 hàng |
|---|---:|---:|
| Tập A, nén | 32,1 MB/s | 29,3 MB/s |
| Tập A, cỡ so với trước | −0,043% | −0,007% |
| pv9068-environment | 1.544.561 | 1.512.834 |
| nso-loads-20hz | 2.444.711 | 2.428.404 |
| pv9068-combiner | 4.087.222 | 4.060.215 |

Tôi không tự đổi, vì lý do để đổi đến từ 12 bảng gốc, mà 12 bảng này không được dùng để chỉnh. Ba số ở cột phải chỉ đo để tìm nguyên nhân.

So với Pcodec mức 8, 12 bảng nay nhỏ hơn 29,6% (trước 29,7%), tập B vẫn 5,1%. nso-mast-20hz thua Pcodec 0,7% (trước 0,6%).

## Đã làm gì

Không đổi định dạng. Bốn việc đầu giữ nguyên cỡ của mọi bảng trong tập A:

1. **Tìm lưới của cột một lần.** Trước đây cách "tự nó" và cách "có cột khác giúp" mỗi cách làm lại từ đầu.
2. **Không ghi thử cách chắc chắn thua.** Khi ước lượng cho thấy cột khác giúp được trên 3%, bỏ qua lần ghi "tự nó". Trên tập A, mọi cột được ước lượng lợi từ 2% trở lên (59 cột) đều nhỏ hơn thật, ít nhất 1,4%. Vẫn ghi cả hai khi cột dùng danh sách bước, vì ước lượng không biết đến danh sách.
3. **Bớt tính thừa:** chỉ tính hàng cần dùng của ma trận tương quan, chỉ sắp xếp những bước gặp nhiều lần, bỏ sớm các cặp cột vô vọng, dò số cột không tính lại cùng một giá trị.
4. **Thử định dạng v1 bằng một mẫu thay vì hai.** Trên 235 cột dài của tập A, nó không thắng lần nào; vẫn giữ làm lưới an toàn.
5. **Tìm trọng số và cột "động cùng lúc" trên 2.048 hàng.** Đây là việc duy nhất làm đổi cỡ trên tập A. Nó từng giúp nhanh thêm khoảng 23%, nhưng sau việc 3 thì chỉ còn khoảng 9%. 1.024 hàng làm tập A lớn thêm 0,2% nên không dùng.

## `-x` gần như không đổi

`-x` dành cho file nhỏ nhất, nên không dùng việc 2 và việc 5. Bản làm dở có dùng, và lần đo 12 bảng gốc với bản đó cho thấy `-x` lớn thêm 0,5%, riêng pv2107-electrical lại lớn hơn chế độ thường 0,03%. Tôi bỏ hai đường tắt đó khỏi `-x`; tổng 12 bảng nay là 24.763.308 byte, so với 24.762.881 [đã công bố](benchmark-261226-1700-pied-piper-ts-parts-report.md) (+427 byte), và không bảng nào lớn hơn chế độ thường.

## Tương thích

Định dạng không đổi: `pp` bản trước giải được archive mới, và ngược lại. Archive của cùng một file có thể khác byte so với bản trước.

## Kiểm chứng

| Việc | Kết quả |
|---|---|
| Khôi phục | cả 30 bảng đúng từng bit |
| Bộ test | cả 5 bộ (122 test) và `test-fuzz` đều đạt; ba bộ `ts`, `csv`, `roundtrip` đạt cả dưới ASan và UBSan |
| ThreadSanitizer | nén và giải 4 luồng, 4 bảng: không cảnh báo |
| Fuzz theo độ phủ | 2 phút × 3 bộ: không lỗi |
| Hash đã công bố | 254 archive không đổi |
| Trình biên dịch và số luồng | gcc một luồng và clang ba luồng cho archive trùng nhau trên 9 bảng tập A |

Tốc độ là lần tốt nhất trong 5 lần đo với bảng nhỏ, 2 lần với bảng trên 8 MB và 1 lần với bảng trên 40 MB, trên máy ảo 4 nhân. Số trước và sau đo xen kẽ trong cùng một phiên.
