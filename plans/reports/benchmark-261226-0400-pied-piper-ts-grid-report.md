# `ts` giai đoạn 1: tìm lưới của cột

Ngày: 2026-12-26. Kế hoạch: [ba giai đoạn](../plan-261225-ts-three-stages.md). Số từng bảng: [CSV](benchmark-261226-ts-grid.csv).

## Kết luận

**Giai đoạn 1 đạt mọi mốc đã đặt.** `ts` từ chỗ lớn hơn Pcodec mức 8 nay đã nhỏ hơn, trên cả ba tập đo:

| Tập | Bảng | `ts` trước | **`ts` nay** | Pcodec 8 | So với Pcodec | Thắng / thua |
|---|---:|---:|---:|---:|---:|---|
| A, dùng để phát triển | 9 | 3.680.574 | **2.320.747** | 3.156.390 | −26,5% | 9 / 0 |
| **B, chưa xem khi viết mã** | 9 | 1.196.445 | **949.028** | 989.279 | **−4,1%** | 8 / 1 |
| 12 bảng gốc, đo một lần | 12 | 43.526.354 | **31.200.059** | 37.802.882 | −17,5% | 11 / 1 |

Pcodec vẫn **giải nhanh hơn khoảng 10 lần** (1.594 so với 156 MB/s) và nén nhanh hơn 2,4 lần.

## Các mốc

| Tiêu chí | Ngưỡng | Đo được | |
|---|---|---|---|
| Tập B, tổng | ≤ Pcodec mức 8 | 949.028 / 989.279 | đạt |
| Tập A, tổng | ≤ 3.000.000 byte | 2.320.747 | đạt |
| Từng cột so với `ts` trước | không quá +0,5% | không cột nào lớn thêm, trong 179 cột của A và B | đạt |
| Cột trống hoặc không đổi | ≤ 100 byte cả archive | 64–92 byte với 210.000 ô, 9 giá trị khác nhau; mỗi block 512 KB thêm vài byte | đạt |
| Giải nén, một luồng | ≥ 120 MB/s | 140–146 MB/s | đạt |
| Nén và tự kiểm, một luồng | ≥ 40 MB/s | 44–46 MB/s | đạt |

Tốc độ đo trên 129 cột của tập A, cộng thời gian nhanh nhất trong ba lần của từng cột, gồm cả mở và ghi file. Trong cùng phép đo, `ts` trước giải 131 MB/s và nén 61 MB/s. Tốc độ máy ảo dao động tới 1,5 lần giữa các lần chạy; lúc máy chậm, một bản gần cuối đo được 42,6 và 135,9 MB/s.

## Đã làm gì

1. **Tìm bước.** Giá trị là số đếm nhân một bước: thập phân, bội của một số nguyên, phân số như 1/600 hay 110/273, bước thực có độ lệch gốc, hoặc số thập phân lưu dạng float32. Phần làm tròn còn lại thành một luồng sửa riêng.
2. **Ô trống** đi một luồng "có / không". Số lạc hẳn khỏi lưới đi cùng đường đó.
3. **Cột không đổi** chỉ còn vài byte mỗi block.
4. **`ts` mặc định tự kiểm** sau khi nén.

Ba việc phát sinh, không có trong kế hoạch:

- **Danh sách hiệu số hay gặp.** Ở sàn đo lực, hiệu số giữa hai mẫu chỉ có khoảng 183 giá trị. Gọi chúng bằng số thứ tự đưa cột `Fz` từ 88 KB về 40 KB; Pcodec 54 KB.
- **Range coder 64 bit** cho riêng `ts`, để giữ tốc độ dù mô hình lớn hơn.
- **Không tạo thread khi chỉ có một việc.** File nhỏ mở nhanh hơn, ở mọi codec.

## Tập B

Chín bảng, chọn và ghi SHA-256 trong commit `a144b3a`, trước khi có dòng mã nào. Mã được chốt ở `cd265fe` rồi mới đo, **một lần**, và không sửa gì sau đó. Danh sách: `bench/ts-holdout.json`.

| Bảng | Nội dung | `ts` trước | `ts` nay | Pcodec 8 | nay / Pcodec |
|---|---|---:|---:|---:|---:|
| cpap-4normal | máy thở, nhịp thường | 157.799 | **128.174** | 131.023 | 0,978 |
| cpap-4short | máy thở, nhịp ngắn | 144.883 | **109.672** | 113.031 | 0,970 |
| cpap-7long | máy thở, nhịp dài | 561.943 | **438.454** | 468.733 | 0,935 |
| gsod-ohare | thời tiết theo ngày, 24 năm | 105.617 | **84.488** | 95.882 | 0,881 |
| pvdaq-10100 | điện mặt trời | 29.817 | **23.986** | 24.568 | 0,976 |
| pvdaq-10500 | điện mặt trời | 33.055 | **26.383** | 27.317 | 0,966 |
| wearable-bvp | mạch máu ở cổ tay, 64 Hz | 149.320 | 129.883 | **117.327** | **1,107** |
| wearable-eda | độ dẫn da | 13.045 | **7.145** | 9.739 | 0,734 |
| wearable-temp | nhiệt độ da | 966 | **843** | 1.659 | 0,508 |

Tập này nhỏ (4,3 MB số), và phần thắng ở máy thở và điện mặt trời chỉ 2–7%. Nên đọc là "không còn thua", chứ chưa phải "hơn hẳn".

## 12 bảng gốc

Không dùng để chỉnh; đo một lần sau khi chốt mã. Nén từng cột.

| Bảng | `ts` trước | `ts` nay | Pcodec 8 | nay / Pcodec |
|---|---:|---:|---:|---:|
| pv2105-inverter | 4.121.320 | **2.116.732** | 2.396.691 | 0,883 |
| pv2105-environment | 8.265 | **7.652** | 7.882 | 0,971 |
| pv2107-electrical | 9.820.978 | **8.341.899** | 10.745.968 | 0,776 |
| pv2107-irradiance | 610.012 | **387.971** | 595.361 | 0,652 |
| pv2107-meter | 408.562 | **132.309** | 280.713 | 0,471 |
| pv9068-environment | 2.844.915 | **2.500.818** | 4.041.419 | 0,619 |
| pv9068-combiner | 5.526.381 | **4.605.187** | 6.404.978 | 0,719 |
| pv9068-meter | 2.213.603 | **966.581** | 1.306.646 | 0,740 |
| nso-loads-1min | 1.101.512 | **897.862** | 999.666 | 0,898 |
| nso-loads-20hz | 5.359.406 | **3.427.431** | 4.480.580 | 0,765 |
| nso-mast-20hz | 11.455.485 | 7.776.705 | **6.480.428** | **1,200** |
| noaa-ohare | 55.915 | **38.912** | 62.550 | 0,622 |
| **Tổng** | **43.526.354** | **31.200.059** | **37.802.882** | **0,825** |

- **`ts` thường nay nhỏ hơn cả `-x` của hôm qua** (32.714.873 byte), mà giải nhanh hơn khoảng 170 lần.
- **`-x`, từng cột**, được lợi theo vì nó thử cả `ts` mới: 28.203.203 byte, nhỏ hơn trước 13,8%, không bảng nào lớn lên.
- **So với OpenZL có huấn luyện**, trên 10 bảng nó chạy xong (18.982.961 byte): `-x` nay **nhỏ hơn 12,0%** (16.702.607), trước đó lớn hơn 7,6%. `ts` thường còn lớn hơn 2,4% (19.430.729), trước đó 49%.
- **Theo từng bảng**, "ngang" là lệch không quá 2%:

| Đối thủ | `ts` thắng / ngang / thua | `-x` thắng / ngang / thua |
|---|---|---|
| Pcodec mức 8 | 11 / 0 / 1 | 12 / 0 / 0 |
| Pcodec mức 12 | 11 / 0 / 1 | 12 / 0 / 0 |
| `xz -9e` | 10 / 1 / 1 | 11 / 1 / 0 |
| OpenZL có huấn luyện, 10 bảng | 6 / 2 / 2 | 9 / 0 / 1 |

Số của các đối thủ lấy từ [lần đo hôm trước](benchmark-261225-sensor-numbers.csv); riêng Pcodec mức 8 đo lại và trùng từng byte.

- **Cả bảng trong một file** còn 80.884.019 byte (trước 106.419.230), vẫn gấp 2,6 lần nén từng cột. Đây là việc của giai đoạn 2.

## Chỗ chưa tốt

- **Hai bảng còn thua Pcodec:** nso-mast-20hz +20%, wearable-bvp +10,7%. Tôi chưa tìm nguyên nhân, vì xem hai bảng này rồi chỉnh theo sẽ phá quy tắc đo.
- **Có chỗ lớn lên so với `ts` trước.** Bảng pv2105-inverter nén **gộp** lớn thêm 1,6%, và hai file tổng hợp thêm 0,5–1,7%. Chốt an toàn chọn giữa cách cũ và mới dựa trên hai đoạn mẫu ngắn, nên có lúc chọn sai. Mốc "không quá 0,5%" tính trên từng cột của A và B nên vẫn đạt.
- **`pp` cũ không đọc được archive `ts` mới**, và báo lỗi thay vì trả dữ liệu sai. Chiều ngược lại vẫn đọc được, có test với ba archive đời cũ.
- **Nén tốn gấp đôi việc hơn trước** vì có tự kiểm; `--no-verify` để tắt.

## Kiểm chứng

| Việc | Kết quả |
|---|---|
| Bộ test | 115 đạt (108 cũ, 7 mới cho `ts`) |
| Cột thử | 45 cột tạo riêng: đủ kiểu bước, NaN mang nhiều dạng bit, −0,0, vô cực, số sát hai đầu dải, 1–50 giá trị |
| Archive `ts` 2 GB, 4 luồng | khôi phục đúng, RAM đỉnh 14 MB |
| Hash đã công bố | 16 dòng telemetry đã cập nhật; 8 archive `ts` thường đổi, 8 archive `-x` giữ nguyên |
| Archive bị phá | 976 archive, không cái nào cho output sai |
| Giới hạn bộ nhớ và phép tính không xác định | bộ test `ts` và khứ hồi sạch dưới ASan và UBSan |
| Fuzz theo độ phủ | 4 phút × 3 bộ (block, khứ hồi, archive), không lỗi |
| gcc và clang | 174/174 archive giống hệt |

Chưa kiểm: ARM, macOS, big-endian. Bộ giải chỉ dùng nhân, chia và làm tròn IEEE đơn lẻ, nên về nguyên tắc cho kết quả như nhau.

## Đo lại

```bash
python3 bench/bench-sensor.py fetch
```

```bash
python3 bench/bench-sensor.py run kq.csv -t "pp, by column" -t "pcodec 8"
```
