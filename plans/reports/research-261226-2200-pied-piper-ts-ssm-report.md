# Giai đoạn 3 của `ts`: SSM trong `-x` trượt mốc, bỏ

Ngày: 2026-12-26. Theo [kế hoạch ba giai đoạn](../plan-261225-ts-three-stages.md). Số của từng biến thể: [CSV](benchmark-261226-ts-ssm.csv).

## Kết luận

**SSM chỉ làm file nhỏ thêm khoảng 0,2% trên tập A, trong khi mốc là 2%.** Ở cùng chi phí tính toán, nó chỉ ngang các bộ đoán thông thường. Theo điểm dừng đã định, tôi bỏ SSM. `pp` không đổi dòng mã nào.

Phép thử cho thấy một hướng khác đáng giá hơn: cho bộ trộn của `-x` chạy trên lưới của cột. Riêng việc đó, không cần SSM, nhỏ thêm khoảng **3%** trên bản nháp. Hướng này chưa được duyệt.

## Mốc

| Tiêu chí | Ngưỡng | Kết quả |
|---|---|---|
| Dung lượng trên tập A | nhỏ thêm ≥ 2% | **trượt**: SSM thêm 0,15–0,25% |
| Đối chứng cùng chi phí | nhỏ hơn đối chứng | **hoà**: hơn ở mức chi phí thấp, kém ở mức cao, chênh tối đa khoảng 0,1% |
| Tập B | ≥ 1,5% | không đo, vì đã dừng ở tập A |
| Tốc độ, trùng hash | – | không xét, vì không viết vào `pp` |

## Vì sao phải đổi nền trước khi thử

Kế hoạch định thêm SSM vào bộ trộn sẵn có. Nhưng đếm trên tập A, bộ trộn (`tsx`) chỉ thắng ở **14,5%** số byte của `-x`. Phần còn lại do các phương pháp nhanh nén: tìm lưới và đoán chéo. Đặt SSM vào chỗ cũ thì nó phải giảm 14% phần đó mới đạt mốc 2%.

Vì vậy bản nháp cho bộ trộn chạy trên số nguyên của lưới, nhận thêm dự đoán của các cột bên trái, rồi mới so SSM với đối chứng trên cùng nền này. Đây là cách thử có lợi cho SSM hơn kế hoạch ban đầu.

## So ở cùng chi phí

Chi phí là số lệnh máy trên ba cột, đo bằng callgrind, tính so với nền.

| Thêm vào nền | Chi phí | Tập A, byte | So với nền |
|---|---:|---:|---:|
| Nền: bộ trộn trên lưới | 1,00 | 2.078.182 | |
| Đối chứng: 4 ngữ cảnh | 1,13 | 2.076.808 | −0,07% |
| **SSM 16 trạng thái, có cổng** | 1,20 | 2.074.125 | −0,20% |
| Đối chứng: 8 ngữ cảnh | 1,26 | 2.075.615 | −0,12% |
| Mạng phi tuyến 16 trạng thái | 1,27 | 2.074.945 | −0,16% |
| **Đối chứng: hồi quy thứ hai + 4 ngữ cảnh** | 1,28 | 2.073.571 | −0,22% |
| SSM 24 trạng thái, có cổng | 1,30 | 2.074.229 | −0,19% |
| SSM 16 có cổng + mạng phi tuyến 8 | 1,33 | 2.073.004 | −0,25% |
| **Đối chứng: hồi quy thứ hai + 8 ngữ cảnh** | 1,40 | 2.072.118 | −0,29% |
| Mạng phi tuyến 32 trạng thái | 1,63 | 2.073.415 | −0,23% |

- **Ở mức chi phí thấp (1,20), SSM nhỉnh hơn đối chứng** khoảng 0,1%. Từ 1,28 trở lên thì đối chứng ngang hoặc hơn.
- **Thêm trạng thái không giúp:** 24 trạng thái không hơn 16.
- **Thêm SSM vào đối chứng tốt** chỉ được thêm khoảng 0,1%.
- **Khoảng một nửa lãi của SSM** đến từ mấy trung bình trượt của độ lớn sai số, tức là một đặc trưng thông thường.

Đã thử: cực thực và cực quay (cho tín hiệu lặp), 8 đến 32 trạng thái, cổng chọn lọc đổi tốc độ quên theo dữ liệu, mạng phi tuyến cố định, đầu vào từ cột khác, và SSM làm đầu vào cho bộ hồi quy. Phần động cố định, chỉ lớp ra học ngay trong lúc nén, đúng như kế hoạch.

## Phát hiện phụ: bộ trộn trên lưới

| Tập A, byte | `-x` hiện nay | Bản nháp, không SSM | |
|---|---:|---:|---:|
| gia-toc-4-vi-tri | 1.067.271 | 1.010.109 | **−5,36%** |
| san-luc | 116.190 | 112.677 | **−3,02%** |
| skab-bom | 211.777 | 210.545 | −0,58% |
| dong-ho-gia-toc | 204.136 | 203.212 | −0,45% |
| eeg-muse | 148.443 | 147.817 | −0,42% |
| dunes-gio-1min | 273.667 | 273.324 | −0,13% |
| nab (hai bảng), dong-ho-nhiet | 120.498 | 120.498 | 0 |
| **Tổng** | 2.141.982 | 2.078.182 | **−2,98%** |

Với đối chứng tốt nhất đã thử (hồi quy thứ hai, 8 lần trễ, 8 ngữ cảnh) thì được −3,33%.

Trước khi tin con số này cần biết:

- **Mới là bản nháp chỉ biết nén.** Chưa có bộ giải, phần đầu cột được ước lượng, nên cỡ thật có thể lệch một chút.
- **Mới đo trên tập A**, là tập dùng để chỉnh. Ở giai đoạn 2, lãi trên tập A là 6,6% còn tập B chỉ 1,0%.
- **90% lãi đến từ một bảng**, gia-toc-4-vi-tri.
- **Giải `-x` chậm đi nhiều ở những bảng được lợi.** gia-toc-4-vi-tri nay giải 28 MB/s, khi đó còn khoảng 2,3 MB/s. Nén lâu thêm khoảng 10%.
- Cần một mã định dạng mới, nên `pp` bản cũ không giải được các archive này.
