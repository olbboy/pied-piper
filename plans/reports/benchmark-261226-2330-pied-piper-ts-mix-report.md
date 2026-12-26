# `-x` trộn ngữ cảnh trên lưới của cột

Ngày: 2026-12-26. Tiếp theo phát hiện phụ ở [báo cáo SSM](research-261226-2200-pied-piper-ts-ssm-report.md). Số từng bảng: [CSV](benchmark-261226-ts-mix.csv).

## Kết luận

**Bảng cảm biến nén bằng `-x` nhỏ thêm 6,2% trên tập A, 1,2% trên tập B và 4,3% trên 12 bảng gốc.** Đạt cả hai mốc đề ra. Không bảng nào to lên, và cả 30 bảng giải ra giống hệt từng byte.

Cái giá là tốc độ giải. Tính chung 12 bảng gốc, 4 luồng, giải còn 2,1 MB/s so với 3,2 trước đó. Bảng nào trước đây giải nhanh thì chậm đi nhiều hơn: `pv2107-electrical` từ 2,4 giây thành 50 giây.

Chế độ thường không đổi một byte nào.

## Mốc

| Tiêu chí | Ngưỡng | Kết quả |
|---|---|---|
| Tập A (được xem và chỉnh) | nhỏ thêm ≥ 2% | **đạt**, 6,2% |
| Tập B (đo một lần, sau khi chốt mã) | nhỏ thêm ≥ 1% | **đạt**, 1,24% |
| Archive cũ | vẫn giải được | đạt |
| Mọi máy ra cùng archive | trùng hash | đạt: gcc `-O0`, `-O2`, `-O3 -march=native`; clang `-O1`, `-O2`, `-O3` có gộp nhân-cộng |

## Kích thước

| Tập | `-x` trước | `-x` nay | |
|---|---:|---:|---:|
| A, 9 bảng | 2.142.761 | 2.009.376 | **−6,22%** |
| B, 9 bảng | 902.846 | 891.672 | **−1,24%** |
| 12 bảng gốc | 24.763.308 | 23.692.149 | **−4,33%** |

Lãi rất không đều giữa các bảng:

| Bảng | Tập | Thay đổi |
|---|---|---:|
| san-luc | A | −53,2% |
| wearable-eda | B | −19,7% |
| noaa-kord-2023 | 12 | −14,2% |
| pv9068-environment | 12 | −14,1% |
| pv9068-combiner | 12 | −10,7% |
| pv9068-meter | 12 | −9,7% |
| gia-toc-4-vi-tri | A | −5,8% |
| wearable-bvp | B | −5,5% |
| gsod-ohare | B | −5,3% |
| ba bảng cpap | B | 0 |
| nso-loads-1min, nab, dunes | 12, A | 0 đến −0,1% |

- **Hai bảng, `san-luc` và `gia-toc-4-vi-tri`, đóng góp 93% số byte tiết kiệm trên tập A.** Bảy bảng còn lại chỉ nhỏ thêm 1,0%. Vì vậy con số 1,2% của tập B gần với điều nên chờ đợi ở dữ liệu lạ hơn là 6,2%.
- **So với OpenZL có huấn luyện**, trên 10 bảng nó chạy được: `-x` nhỏ hơn 25,7%. OpenZL chỉ còn nhỏ hơn ở `pv2105-inverter` (2%), nhưng nó giải nhanh hơn hàng trăm lần.

## Cách làm

Bộ trộn cũ của `-x` (`tsx`) chỉ biết số thập phân, nên nó thua các phương pháp nhanh ở phần lớn số cột: chúng biết bước nhân thật của cảm biến và biết nhìn sang cột khác. Bộ trộn mới (`ts_mix.c`) dùng cả hai thứ đó.

1. **Năm lời đoán** cho mỗi số: số trước, lời đoán chung của block, lời đoán từ các cột bên trái, và hai bộ hồi quy số nguyên tự khớp lại sau mỗi 4 hàng, một nhớ lâu, một nhớ ngắn.
2. **18 ngữ cảnh** cùng bỏ phiếu cho từng bit: gần đây đoán trượt bao nhiêu, đang ở giá trị nào, các lời đoán khác nói gì, ba cột bên trái vừa làm gì.
3. **Khi cột chỉ có ít bước nhảy khác nhau, mã hoá xem đó là bước nào.** Bộ nén liệt kê các bước kèm tần suất, hai bên dựng cùng một cây tìm kiếm chia đôi theo tần suất, và mỗi ngã rẽ là một câu hỏi có/không cho 18 ngữ cảnh. Đây là phần không có trong bản nháp trước, và là lý do `san-luc` giảm hơn nửa: bước của cột này gần như chỉ ra đúng bước của cột kia, dù không có công thức nào nối hai con số.

Các ngữ cảnh được chọn bằng cách loại dần từ 44 xuống 18 trên tập A. Các tham số khác gần như không ảnh hưởng (dưới 0,1%), nên giữ giá trị ban đầu.

## Tốc độ và bộ nhớ

Máy 4 nhân, 4 luồng, thời gian cộng của 12 bảng gốc (398 MB). Chỉ đo một lượt mỗi bản, và máy có nhiễu, nên xem như số gần đúng.

| | Trước | Nay |
|---|---:|---:|
| Nén | 0,92 MB/s | 0,73 MB/s |
| Giải | 3,2 MB/s | 2,1 MB/s |

- Trên tập A, 4 luồng, chênh lệch lớn hơn: giải 12 → 3,1 MB/s, nén 0,48 → 0,35 MB/s.
- Một luồng, bảng toàn cột kiểu mới (`gia-toc-4-vi-tri`): giải 2,5 MB/s, trước là 33.
- Hai bảng lại giải nhanh hơn trước, vì bộ trộn mới thay chỗ một phương pháp còn chậm hơn: `pv2107-meter` 17,7 → 1,2 giây, `pv9068-combiner` 55 → 31 giây.
- RAM không đổi: 135 MB khi nén một luồng, đo trên `pv9068-meter`.
- Cột đoán từ cột bên trái phải đợi cột đó giải xong, nên bảng ít cột không tận dụng được nhiều luồng.

## Kiểm tra

- 124 test đạt, thêm 2 test mới: 89 cột bị ép đi qua bộ trộn dù nó có thắng hay không, và một bảng có cột "vọng" theo cột khác. 1.296 archive bị phá, không cái nào cho kết quả sai.
- Cả 5 bộ test và `test-fuzz` chạy lại dưới ASan và UBSan: sạch. TSan: sạch.
- libFuzzer 3 phút cho mỗi điểm vào (giải block, giải archive, khứ hồi), có hạt giống cho phương pháp mới: không lỗi. Mã mới chạy chậm dưới công cụ này, chỉ khoảng 20 lần mỗi giây, nên số lượt còn ít (3.565 lượt cho điểm vào block).
- So với bản trước trên 89 file: chế độ thường, và `-x` với video, ảnh, CSV, đều giống hệt từng byte. Archive `-x` cũ giải đúng trên 89 file đó và trên 12 bảng gốc.

**Archive `-x` của bảng cảm biến tạo từ bản này cần `pp` mới để giải** (phương pháp 12). `pp` cũ báo block hỏng chứ không cho ra dữ liệu sai.
