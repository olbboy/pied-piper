# Đề xuất: cải tiến `ts` theo ba giai đoạn

Ngày: 2026-12-25. **Trạng thái: giai đoạn 1 xong ngày 26/12/2026, đạt cả các mốc ([báo cáo](reports/benchmark-261226-0400-pied-piper-ts-grid-report.md)). Giai đoạn 2: xong phần tách cột ([báo cáo](reports/benchmark-261226-0600-pied-piper-ts-table-report.md)); phần đoán chéo đã viết và đo, đạt mốc tập A nhưng trượt tập B ([báo cáo](reports/benchmark-261226-1500-pied-piper-ts-join-report.md)); **được giữ theo quyết định ngày 26/12/2026**. Giai đoạn 3: đã thử bằng bản nháp, trượt mốc, bỏ ([báo cáo](reports/research-261226-2200-pied-piper-ts-ssm-report.md)).**

## Tóm tắt

| Giai đoạn | Việc | Mốc phải đạt | Lãi ước tính | Đề xuất |
|---|---|---|---|---|
| 1 | Bội số ẩn, nhiễu làm tròn, cột trống | `ts` từng cột ≤ Pcodec mức 8 trên tập kiểm chưa từng xem | tối đa khoảng 23% so với `ts` hiện nay | **Làm trước** |
| 2 | Đoán chéo giữa các cột | nhỏ thêm ≥ 3% so với giai đoạn 1 | **chưa chắc**: cột khác chỉ giúp rõ ở 2 trên 6 bảng thử | Thử rẻ trước, rồi mới viết |
| 3 | SSM siêu nhỏ, số nguyên, trong `-x` | nhỏ thêm ≥ 2% và thắng phép đối chứng cùng chi phí | không có số để ước tính | Coi là nghiên cứu, làm sau cùng |

## Căn cứ: đo trên dữ liệu khác 12 bảng

Chín bảng mới, 34,7 MB số, dùng làm **tập phát triển (tập A)**. Nén từng cột, đơn vị byte:

| Bảng | Nội dung | `ts` nay | Ước tính sau GĐ 1 | Pcodec 8 | `-x` từng cột |
|---|---|---:|---:|---:|---:|
| skab-bom | bơm nước, rung, áp, dòng, 1 Hz | 251.392 | 250.196 | 233.547 | 233.054 |
| nab-may | nhiệt độ một máy công nghiệp | 155.261 | 83.461 | 84.627 | 138.587 |
| nab-phong | nhiệt độ phòng | 48.380 | 26.755 | 26.807 | 44.533 |
| dunes-gio | cột đo gió, thống kê từng phút | 463.645 | 398.239 | 359.709 | 386.789 |
| dong-ho-gia-toc | gia tốc đeo tay, 32 Hz | 219.618 | 219.608 | 285.891 | 204.316 |
| dong-ho-nhiet | nhiệt độ da | 24.353 | 24.349 | 40.116 | 12.555 |
| gia-toc-4-vi-tri | gia tốc người đi bộ, 100 Hz | 1.404.821 | 1.404.821 | 1.675.021 | 1.259.222 |
| san-luc | sàn đo lực, 1.000 Hz | 391.297 | 237.905 | 257.042 | 365.132 |
| eeg-muse | điện não và chuyển động | 721.807 | 184.718 | 193.630 | 185.410 |
| **Tổng** | | **3.680.574** | **2.830.052** | **3.156.390** | **2.829.598** |

- `ts` lớn hơn Pcodec **16,6%** ở đây, gần đúng mức 15% trên 12 bảng cũ. Điểm yếu là của codec, không phải do chọn dữ liệu.
- Cột "ước tính sau GĐ 1" là **mức lạc quan, không phải kết quả**. Tôi đổi dạng từng cột bằng script rồi nén bằng `pp` hiện nay. Với cột có bội số không phải thập phân, tôi lấy luôn cỡ của Pcodec.
- Nếu chỉ xử lý được bội số thập phân thì còn 3.447.737 byte, vẫn thua 9%. Phần quyết định là **bội số bất kỳ**.

## Giai đoạn 1: bội số ẩn, nhiễu làm tròn, cột trống

**Điều đã thấy.** Nhiều cột có vẻ lộn xộn thực ra là số nguyên nhân với một bước cố định:

| Cột | Giá trị | `ts` nay | Pcodec 8 |
|---|---|---:|---:|
| áp suất bơm (skab) | −0,273216; 0,054711 | 28.726 | 4.093 |
| ngõ phụ (eeg-muse) | 960,1831501831502; 833,2600732600733 | 107.375 | 22.471 |
| gió 11 m (dunes) | 1,8284583333333335; 1,580225 | 11.417 | 4.536 |

**Cách làm.**
1. Tìm bước `b` sao cho giá trị ≈ n × `b`. Lưu `n` như số nguyên, cộng phần lệch nhỏ để khôi phục đúng từng bit. Cách này gộp luôn nhiễu làm tròn, cột trên 7 chữ số thập phân, và bước như 5 phút hay 1/32 giây.
2. Ô trống thành một luồng "có / không" riêng, không còn kéo cả cột khỏi chế độ thập phân.
3. Cột trống hoặc không đổi có dạng ngắn riêng.
4. `ts` thường mặc định tự kiểm sau khi nén, vì hai lỗi mất dữ liệu trước đây đều lọt do thiếu bước này.

**Mốc.**

| Tiêu chí | Ngưỡng |
|---|---|
| Tập B (chưa xem), tổng | ≤ Pcodec mức 8 |
| Tập A, tổng | ≤ 3.000.000 byte, tức nhỏ hơn Pcodec ít nhất 5% |
| Từng cột so với `ts` nay | không cột nào lớn thêm quá 0,5% |
| Cột trống hoặc không đổi | ≤ 100 byte cả archive |
| Tốc độ, một luồng | giải ≥ 120 MB/s; nén ≥ 40 MB/s, đã gồm tự kiểm |

**Điểm dừng:** xong phần tìm bước `b` mà tập A còn trên 3.156.390 byte thì dừng và báo.

## Giai đoạn 2: đoán chéo giữa các cột

**Điều đã thấy.** Phép thử nhanh: một bộ lọc tuyến tính dùng 8 cột bên trái, học trên nửa đầu rồi thử trên nửa sau. So số bit mỗi giá trị với bộ lọc chỉ dùng chính cột đó và với hiệu số đơn giản:

| Bảng | Hiệu số | Chỉ cột đó | Thêm các cột khác |
|---|---:|---:|---:|
| dunes-gio | 14,48 | 14,43 | **14,21** |
| san-luc | 8,17 | 9,49 | **7,88** |
| gia-toc-4-vi-tri | 3,91 | **3,49** | 3,58 |
| skab-bom | **7,73** | 7,76 | 7,98 |
| dong-ho-gia-toc | **1,68** | 1,70 | 1,75 |
| eeg-muse | **1,87** | 2,12 | 2,62 |

Các cột khác chỉ giúp rõ ở hai bảng; ở gia-toc-4-vi-tri, bộ lọc trên chính cột đó còn tốt hơn. Vì vậy bộ nén phải tự chọn cách đoán cho từng cột và được phép không dùng.

**Cách làm.**
1. Tách bảng nhiều cột ra từng cột trước. Đây là phần lãi chắc: bảng gộp hiện lớn gấp 2,4 lần nén từng cột trên 12 bảng cũ.
2. Khi nén, học hệ số cho từng cột, làm tròn thành số nguyên và ghi vào archive. Khi giải chỉ có nhân và cộng số nguyên.

**Mốc.**

| Tiêu chí | Ngưỡng |
|---|---|
| Bảng gộp so với tổng từng cột | không lớn hơn quá 2% |
| Đoán chéo, so với giai đoạn 1 | nhỏ thêm ≥ 3% trên tập A và ≥ 2% trên tập B |
| Giải nén | ≥ 60 MB/s |

**Điểm dừng:** đo bằng script trước, tính cả chỗ chứa hệ số. Lãi dưới 3% trên tập A thì bỏ phần đoán chéo, chỉ giữ phần tách cột.

## Giai đoạn 3: SSM siêu nhỏ trong `-x`

**Cách làm.** Một mạng trạng thái 16–32 số, chạy trên phần dư, thêm một ý kiến vào bộ trộn sẵn có của `-x`. Phần động cố định; chỉ lớp ra được học ngay trong lúc nén và giải. Như vậy không cần tập huấn luyện, không cần kèm trọng số, và tránh lan truyền ngược bằng số nguyên. Toàn bộ là số nguyên để máy nào cũng giải ra giống nhau.

**Mốc**, so với `-x` ngay trước đó:

| Tiêu chí | Ngưỡng |
|---|---|
| Dung lượng | nhỏ thêm ≥ 2% trên tập A và ≥ 1,5% trên tập B |
| Đối chứng | nhỏ hơn bản dùng cùng thời gian tính cho các bộ đoán thông thường |
| Tốc độ | không dưới một nửa hiện nay |
| Archive | trùng hash giữa gcc và clang, ở nhiều mức tối ưu |

**Điểm dừng:** không thắng đối chứng thì bỏ, và ghi vào mục "Đã thử và bỏ". Tôi đánh giá giai đoạn này rủi ro nhất: `-x` đã có nhiều bộ đoán tự thích nghi, phần còn lại có thể chỉ là nhiễu.

## Quy tắc đo

- **12 bảng cũ:** không tinh chỉnh, không huấn luyện. Chỉ đo một lần khi mỗi giai đoạn đã chốt, để báo cáo.
- **Tập A:** được xem và chỉnh thoải mái.
- **Tập B:** chọn file và ghi SHA-256 trước khi viết mã, chỉ đo khi đã chốt. Nếu trượt rồi sửa theo nó thì nó thành tập A, và phải tìm tập B mới. Nguồn dự kiến:

| Nguồn | Nội dung | Giấy phép |
|---|---|---|
| PhysioNet `cpap-data-canterbury` | áp suất và lưu lượng máy thở | CC BY-SA 4.0 |
| NOAA GSOD | tóm tắt thời tiết theo ngày | dữ liệu chính phủ Mỹ |
| OEDI PVDAQ, hệ thống nhỏ chưa dùng | điện mặt trời | CC BY 3.0 US |

- **Còn thiếu:** rung máy tần số cao và dữ liệu dây chuyền thật. Nếu bạn có file loại này, đó là tập B tốt nhất.

## Tương thích

- Archive cũ giải được như trước: đường giải cũ giữ nguyên, có test bằng archive tạo từ bản hiện nay.
- Dữ liệu mới dùng mã chế độ mới trong block `ts`. `pp` bản cũ gặp archive mới sẽ báo lỗi rõ ràng, không cho ra dữ liệu sai.
- Mỗi giai đoạn phải qua đủ bộ test, sanitizer và fuzz trước khi push.

## Nguồn của tập A

Chỉ tải để đo, không đưa vào repo.

| Bảng | Nguồn | Giấy phép | Phần dùng | SHA-256 của phần đã tải |
|---|---|---|---|---|
| skab-bom | GitHub `waico/skab` @ `b2c0d46`, `data/valve1/*.csv` | GPL-3.0 | 16 file nối tiếp | theo commit |
| nab-may, nab-phong | GitHub `numenta/nab` @ `ea702d7`, `data/realKnownCause` | MIT | cả file | theo commit |
| dunes-gio | OEDI `crescent_dunes/inflow_mast_1min`, 14/3/2024 | chưa xác nhận | cả file | `bc0bea59…fe6e5a1` |
| dong-ho-gia-toc | PhysioNet `big-ideas-glycemic-wearable` 1.1.2, `ACC_001` | ODC-By | 8 MB đầu | `5d1a0daa…ec3c61c9` |
| dong-ho-nhiet | như trên, `TEMP_001` | ODC-By | 8 MB đầu | `6a41ef43…0441f1e8` |
| gia-toc-4-vi-tri | PhysioNet `accelerometry-walk-climb-drive`, `id00b70b13` | ODbL | 12 MB đầu | `d1b45e95…0ec3f05` |
| san-luc | PhysioNet `body-sway-music-vr`, `S1/ECL1` | ODC-By | cả file | `54132ecf…16f235a` |
| eeg-muse | PhysioNet `consumer-grade-wearables`, `pilot/0/baseline/muse_eeg` | ODbL | 8 MB đầu | `ac5b9fb2…8064a645` |

Mỗi cột lấy tối đa 200.000 giá trị. Các cột chữ bị bỏ. Pcodec 1.1.0, mức 8.

## Cần bạn quyết định

Phần tách cột đã xong, theo lựa chọn ngày 26/12/2026.

1. **Đoán chéo giữa các cột: đã quyết định giữ**, dù một mốc trượt. Tập A giảm 6,57% (mốc 3%), tập B chỉ 0,97% (mốc 2%), 12 bảng gốc giảm 14,83%.
2. **Giai đoạn 3: đã duyệt và thử ngày 26/12/2026, dừng ở điểm dừng.** SSM chỉ thêm khoảng 0,2% trên tập A (mốc 2%) và không thắng đối chứng.
3. **Bộ trộn của `-x` chạy trên lưới: đã duyệt và làm ngày 26/12/2026, đạt mốc** ([báo cáo](reports/benchmark-261226-2330-pied-piper-ts-mix-report.md)). Không phải SSM. Nhỏ thêm 6,2% trên tập A (mốc 2%) và 1,24% trên tập B (mốc 1%).

Tập B đã đo ba lần, chưa chỉnh gì theo nó, nên còn dùng lại được. 12 bảng gốc cũng đã đo thêm một lần, sau khi chốt mã.
