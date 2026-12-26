# `ts` nén bảng nhanh hơn 1,5 lần nữa, cỡ giữ nguyên

Ngày: 2026-12-27. Số từng bảng: [CSV](benchmark-261227-ts-speed-2.csv). Tiếp theo [lần tăng tốc trước](benchmark-261226-1900-pied-piper-ts-speed-report.md). Đây là chế độ thường, không có `-x`.

## Kết quả

| Bỏ tự kiểm | Nén, 1 luồng | Nén, 4 luồng | Giải, 1 luồng | Cỡ, byte |
|---|---:|---:|---:|---:|
| 12 bảng gốc, 398 MB | 30,5 → **47,3** MB/s (×1,55) | 90 → **135** (×1,50) | 104 → 111 | 26.559.711 → 26.560.053 (+0,001%) |
| Tập A, 9 bảng, dùng để chỉnh | 29,2 → **44,1** (×1,51) | 57 → **87** (×1,51) | 121 → 121 | 2.163.955, trùng từng byte |
| Tập B, 9 bảng nhỏ, chỉ đo khi đã chốt mã | 10,8 → **15,5** (×1,43) | 15 → **20** (×1,36) | 71 → 71 | 938.318, trùng từng byte |

- **Không bảng nào chậm đi, trừ một file nhỏ:** wearable-temp, 65 KB, 10,1 → 9,5 MB/s, nằm trong sai số đo.
- **24 trên 30 bảng cho archive trùng từng byte.** Sáu bảng còn lại: bốn lớn thêm, nhiều nhất 744 byte (nso-loads-20hz, +0,031%), hai nhỏ đi.
- **Tốn thêm ít RAM:** nhiều nhất khoảng 11 MB với một luồng (pv9068-environment, 47 → 58 MB). Bảng 39 cột, 1 GB, 4 luồng: 127 → 130 MB.
- **Cột đơn cũng được lợi:** 116 MB telemetry tổng hợp, một luồng, nén 61 → 67 MB/s, bỏ tự kiểm 100 → 121.

## So với trước khi có đoán chéo cột

Báo cáo trước nói nén bảng còn chậm hơn khoảng 40% so với khi chưa đoán chéo. Đo lại cả ba bản cạnh nhau, một luồng, bỏ tự kiểm:

| | Chưa đoán chéo | Trước lần này | Nay | Cỡ nay so với chưa đoán chéo |
|---|---:|---:|---:|---:|
| Tập A | 43,6 MB/s | 28,9 | **43,9** | −6,6% |
| Tập B | 13,1 MB/s | 10,8 | **15,5** | −1,0% |
| 12 bảng gốc | **72,7 MB/s** | 29,2 | 45,8 | −14,8% |

**Tập A và B đã lấy lại đủ tốc độ. 12 bảng gốc thì chưa: vẫn chậm hơn 37%.** Các bảng này có nhiều cột liên quan nhau, nên việc tìm cột nào giúp cột nào chiếm phần lớn thời gian.

## Đã làm gì

1. **Mỗi cột chỉ được xem xét một lần.** Trước đây mỗi cột bên phải đều tự đọc và tính lại những cột bên trái nó. Nay kết quả được giữ và dùng chung giữa các luồng, rồi bỏ đi khi không còn ai cần.
2. **Không tính lại phần dư.** Phần còn lại sau khi đoán được tính một lần, rồi dùng cho cả ước lượng lẫn ghi thật.
3. **Vòng lặp AVX2** cho tính tổng, sai phân và đếm bit. Phép cộng số thực luôn theo cùng một thứ tự, nên archive giống nhau trên máy có và không có AVX2.
4. **Dừng sớm khi chắc chắn thua:** định dạng v1, các số chữ số thập phân và các số cột không còn cơ hội.
5. **Bớt lần ghi thử "tự nó".** Ngưỡng bỏ qua hạ từ 3% xuống 1,5% lợi ước lượng. Trên tập A, mọi cột từ 1% trở lên đều lợi thật.

## Đã thử và bỏ

Đếm bit thay cho ghi thử khi chọn độ mạnh của gợi ý, cộng với dùng lại các cột vừa tách của nhóm trước: chỉ nhanh thêm 3%, nhưng mã dài hơn và phụ thuộc vào `log2` của từng máy.

## Tương thích

Định dạng không đổi. Trên cả 30 bảng, `pp` bản trước giải được archive mới và ngược lại. 21 archive `-x` tạo bằng bản cũ cũng giải đúng.

## Kiểm chứng

| Việc | Kết quả |
|---|---|
| Khôi phục | cả 30 bảng đúng từng bit |
| Bộ test | 125 test đạt, và đạt lần nữa dưới ASan và UBSan; `test-fuzz` đạt |
| So với bản trước trên 175 file thử | archive trùng từng byte, cả chế độ thường lẫn `-x` |
| 797 bảng ngẫu nhiên | 42 bảng khác byte, tổng cỡ chênh dưới 0,003%, đều giải đúng, kể cả bằng bản cũ |
| Bản dựng và số luồng | gcc, clang, `-O0`, `-march=native`, tắt AVX2: trùng nhau trên 10 bảng; 1 và 4 luồng: trùng nhau trên 30 bảng |
| ThreadSanitizer | nén 5 bảng và giải 4 bảng bằng 4 luồng: không cảnh báo |
| Archive bị phá | 278 cái, giải nhiều luồng: đều bị từ chối, không treo |
| Fuzz theo độ phủ | chạy lại toàn bộ kho mẫu của 4 bộ (9.192 mẫu), rồi 4 phút tìm đầu vào mới cho 3 bộ liên quan: không lỗi |

Tốc độ là lần tốt nhất trong 9 lượt (tập A và B) và 4 lượt (12 bảng gốc), hai bản chạy xen kẽ trên cùng máy ảo 4 nhân. Một luồng tính theo thời gian CPU, bốn luồng theo đồng hồ. Riêng bảng ba bản đo 7 và 2 lượt. Máy ảo nhiễu, nên nên nhìn tỷ lệ hơn là số tuyệt đối.
