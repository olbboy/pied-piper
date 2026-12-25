# Dữ liệu cảm biến thật, với đối thủ thật

Ngày: 2026-12-25. Trước đây `ts` chỉ được đo trên dữ liệu tổng hợp, so với công cụ nén tổng quát. Báo cáo này dùng số đo vận hành thật và các bộ nén chuyên cho số.

## Kết luận

| Câu hỏi | Trả lời |
|---|---|
| `pp -x` có nhỏ nhất không? | **Chỉ khi không tính OpenZL có huấn luyện.** Nó nhỏ hơn Pcodec mức 12 khoảng 9% (thắng 8 bảng, ngang 1, thua 3), nhưng lớn hơn OpenZL có huấn luyện 8% trên 10 bảng công cụ này chạy xong. Giải nén chậm hơn cả hai khoảng 1.000 lần trở lên |
| `pp` thường có cạnh tranh được không? | **Thua Pcodec mức 8**: lớn hơn 15%, thắng 4 bảng, thua 8, nén chậm hơn 3 lần, giải chậm hơn 9,5 lần |
| Đưa cả bảng vào một file `.f64` thì sao? | **Thua nặng**: lớn gấp 2,4 lần so với nén từng cột |
| Có lỗi nào lộ ra không? | **Có, một lỗi mất dữ liệu**, đã sửa: cột thập phân chứa −0,0 nén được nhưng không giải được |
| File CSV gốc thì sao? | `pp -x` nhỏ hơn `xz` 45% trên 6 file. `pp` thường thua cả `xz` lẫn `zstd` |

## 1. Bảng số, 12 bảng, 398 MB

Mỗi cột là số 64-bit. "Từng cột" nghĩa là mỗi cột nén riêng; "cả bảng" nghĩa là một file `.f64` xếp theo hàng.

| Công cụ | Byte | Tỉ lệ | Nén MB/s | Giải MB/s |
|---|---:|---:|---:|---:|
| **`pp -x`, từng cột** | **32.714.873** | **12,17** | 0,81 | 0,92 |
| Pcodec mức 12 | 36.110.179 | 11,03 | 48 | 1.411 |
| `xz -9e` | 37.638.552 | 10,58 | 1,8 | 176 |
| Pcodec mức 8 | 37.802.882 | 10,54 | 179 | **1.474** |
| `pp -x`, cả bảng | 41.743.299 | 9,54 | 0,51 | 0,54 |
| **`pp`, từng cột** | 43.526.354 | 9,15 | 60 | 155 |
| OpenZL, chưa huấn luyện | 45.616.817 | 8,73 | 109 | 724 |
| `zstd -19` | 45.795.095 | 8,70 | 3,1 | 892 |
| Parquet + zstd 19 | 52.397.469 | 7,60 | 22 | 876 |
| Parquet + zstd 3 | 55.449.841 | 7,18 | 236 | 1.042 |
| `zstd -3` | 61.645.300 | 6,46 | 320 | 905 |
| Parquet, tách byte, zstd 19 | 90.898.007 | 4,38 | 3,8 | 722 |
| Parquet, tách byte, zstd 3 | 99.898.060 | 3,99 | 271 | 845 |
| **`pp`, cả bảng** | 106.419.230 | 3,74 | 53 | 120 |
| ALP | 123.039.629 | 3,24 | **1.686** | **4.491** |

### OpenZL có huấn luyện

OpenZL có thể **huấn luyện** một cách nén riêng cho từng bảng trước khi nén. Trong giới hạn 600 giây mỗi bảng, nó xong 10 trên 12 bảng; pv2107-electrical và nso-loads-20hz bị dừng. Trên đúng 10 bảng đó, 251 MB:

| Công cụ | Byte | Tỉ lệ |
|---|---:|---:|
| **OpenZL có huấn luyện** | **18.982.961** | **13,24** |
| `pp -x`, từng cột | 20.424.602 | 12,31 |
| Pcodec mức 12 | 21.312.550 | 11,80 |
| `xz -9e` | 22.434.420 | 11,21 |
| Pcodec mức 8 | 22.576.334 | 11,14 |
| OpenZL, chưa huấn luyện | 23.677.606 | 10,62 |
| `pp`, từng cột | 28.345.970 | 8,87 |

Nó nhỏ hơn `pp -x` 7%, và so từng bảng thì `pp -x` **thắng 3, ngang 1, thua 6**. Nó giải nén 849 MB/s, còn `pp -x` khoảng 1 MB/s. Hai điều cần biết khi đọc số này:

- Nó được huấn luyện trên chính bảng đem nén, mất 92–538 giây mỗi bảng.
- Bộ nén đã huấn luyện không được tính vào dung lượng.

### Thắng, ngang, thua

Theo từng bảng, "ngang" là lệch không quá 2%.

| Đối thủ | `pp`, từng cột | `pp -x`, từng cột |
|---|---|---|
| Pcodec mức 8 | 4 / 0 / 8 | 8 / 1 / 3 |
| Pcodec mức 12 | 4 / 0 / 8 | 8 / 1 / 3 |
| ALP | 12 / 0 / 0 | 12 / 0 / 0 |
| OpenZL, chưa huấn luyện | 7 / 0 / 5 | 10 / 0 / 2 |
| OpenZL có huấn luyện, 10 bảng | 1 / 1 / 8 | 3 / 1 / 6 |
| Parquet + zstd 3 | 9 / 1 / 2 | 12 / 0 / 0 |
| Parquet + zstd 19 | 9 / 0 / 3 | 12 / 0 / 0 |
| `zstd -19` | 7 / 1 / 4 | 11 / 1 / 0 |
| `xz -9e` | 6 / 0 / 6 | 9 / 1 / 2 |

ALP được thiết kế để quét dữ liệu trong bộ nhớ và nhanh hơn mọi thứ ở đây hơn 3 lần khi giải. So dung lượng với nó thì thắng dễ, nhưng không phải cùng một việc.

### Từng bảng

| Bảng | `pp` | `pp -x` | Pcodec 8 | Pcodec 12 | OpenZL | `xz -9e` |
|---|---:|---:|---:|---:|---:|---:|
| pv2105-inverter | 4.121.320 | 3.078.651 | 2.396.691 | 2.346.978 | **2.289.511** | 2.671.004 |
| pv2105-environment | 8.265 | **6.831** | 7.882 | 7.842 | 18.957 | 76.304 |
| pv2107-electrical | 9.820.978 | **9.002.508** | 10.745.968 | 10.621.427 | 17.021.512 | 10.999.116 |
| pv2107-irradiance | 610.012 | 656.081 | 595.361 | **592.980** | 723.707 | 976.052 |
| pv2107-meter | 408.562 | 381.365 | 280.713 | 206.383 | **199.404** | 602.168 |
| pv9068-environment | 2.844.915 | **2.501.306** | 4.041.419 | 3.512.594 | 4.960.741 | 2.981.308 |
| pv9068-combiner | 5.526.381 | **5.281.624** | 6.404.978 | 5.921.749 | 6.027.442 | 5.304.984 |
| pv9068-meter | 2.213.603 | **1.095.926** | 1.306.646 | 1.266.221 | 1.408.350 | 1.382.856 |
| nso-loads-1min | 1.101.512 | 964.949 | 999.666 | 995.690 | 1.297.730 | **903.720** |
| nso-loads-20hz | 5.359.406 | **3.287.763** | 4.480.580 | 4.176.202 | 4.917.699 | 4.205.016 |
| nso-mast-20hz | 11.455.485 | 6.412.113 | 6.480.428 | **6.402.453** | 6.691.861 | 7.469.984 |
| noaa-ohare | 55.915 | **45.756** | 62.550 | 59.660 | 59.903 | 66.040 |

`pp -x` không phải lúc nào cũng nhỏ hơn `pp` thường: ở pv2107-irradiance nó lớn hơn 7,6%.

## 2. Vì sao `pp` thường thua

Xem từng cột thì `pp` không thua đều. Với số thập phân gọn (nhiệt độ, dòng điện, rung), nó thường nhỏ hơn Pcodec 10–30%. Phần thua đến từ bốn chỗ:

1. **Cột có nhiễu làm tròn.** Giá trị như `0,2999999999999999` không khớp số thập phân nào nên cả block rơi về chế độ XOR. Gió đứng ở độ cao 3 m: lớn gấp 6,6 lần Pcodec.
2. **Cột quá 7 chữ số thập phân.** Hệ số công suất `0,991735537`: gấp 2,2 lần.
3. **Cột rỗng hoặc rất ngắn.** Khung archive và bảng xác suất tốn khoảng 350 byte, Pcodec tốn 29.
4. **Bảng nhiều cột trong một file.** Khi khoảng một phần tư số giá trị trở lên là ô trống hoặc không phải số thập phân gọn, cả block mất chế độ thập phân. Ba bảng `nso` rơi vào trường hợp này (25%, 63% và 87%). Các bảng `pv` và `noaa` cũng lớn hơn nén từng cột nhưng không phải vì lý do này; nguyên nhân chưa tìm.

Không chỗ nào được chỉnh theo dữ liệu này. Nếu sửa, cần đo lại trên dữ liệu khác, vì 12 bảng này khi đó đã thành tập phát triển.

## 3. File CSV gốc

Sáu file, 66 MB, nén nguyên văn bản:

| Công cụ | Byte | Tỉ lệ | Nén MB/s | Giải MB/s |
|---|---:|---:|---:|---:|
| **`pp -x -b 64`** | **3.744.791** | **17,72** | 0,17 | 0,19 |
| `pp -x` | 3.870.414 | 17,15 | 0,19 | 0,20 |
| OpenZL, profile CSV, có huấn luyện | 4.045.231 | 16,41 | 42 | 213 |
| `xz -9e` | 7.072.144 | 9,38 | 0,65 | 98 |
| OpenZL, profile CSV, chưa huấn luyện | 7.626.598 | 8,70 | 53 | 288 |
| `zstd -19` | 7.844.740 | 8,46 | 1,0 | 608 |
| `pp` thường (`lz`) | 8.895.629 | 7,46 | 0,39 | 93 |

`pp` thường thua `xz` và `zstd -19` cả về dung lượng lẫn tốc độ nén. Nó còn chậm hơn nhiều so với 4,5 MB/s ghi trong tài liệu cho dữ liệu khác, có lẽ vì CSV có rất nhiều đoạn lặp dài.

### Điều này nói gì về codec CSV

Năm file mặt trời có cùng nội dung ở cả hai dạng, nên so được trực tiếp:

| Cách nén | Byte |
|---|---:|
| **CSV nguyên văn, `pp -x`** | **3.532.244** |
| Số nhị phân, Pcodec mức 12 | 4.420.404 |
| Số nhị phân, `pp -x`, từng cột | 5.218.854 |
| CSV nguyên văn, `xz -9e` | 6.529.616 |
| Số nhị phân, `pp`, từng cột | 7.361.762 |

Nén CSV như văn bản bằng `-x` cho file **nhỏ hơn cả nén các con số**. Văn bản giữ đúng chữ số người ta ghi, và mô hình thấy được các cột cạnh nhau. Vì vậy một codec CSV "tách số rồi nén như `ts`" sẽ thua `pp -x` về dung lượng, và thua cả `xz`, dù nhanh hơn nhiều.

Hướng có lãi hơn, thử nhanh trên hai file: chỉ **xếp lại văn bản theo cột** rồi nén bằng `-x -b 64`.

| File | CSV, `-x -b 64` | Xếp theo cột, `-x -b 64` | Nhỏ hơn |
|---|---:|---:|---:|
| pv2105-inverter | 1.782.165 | **1.574.222** | 11,7% |
| pv2107-meter | 154.078 | **129.329** | 16,1% |

Đây mới là phép thử bằng script, chưa phải codec, và mới trên hai file.

## 4. Lỗi mất dữ liệu tìm thấy

`ts` kiểm khứ hồi bằng phép so `!=`, mà −0,0 bằng 0,0. Cột thập phân có một giá trị −0,0 được ghi thành 0,0, archive sai CRC và không giải được, trong khi `pp c` báo thành công. 20 trên 322 cột của hai bảng tải trọng gặp lỗi này. `-x` tự kiểm nên báo lỗi ngay, trừ khi tắt bằng `--no-verify`. Đã sửa và có test; archive nào trước đây giải được thì không đổi.

Đây là lỗi thứ hai kiểu này của `ts` thường, sau lỗi cột timestamp bị ngắt. Cả hai đều sẽ bị chặn nếu `ts` mặc định tự kiểm sau khi nén như `-x`.

## 5. Dữ liệu

Chọn trước khi đo, không file nào dùng để chỉnh codec. URL và SHA-256 đầy đủ ở [sensor-corpus.json](../../bench/sensor-corpus.json).

| Bảng | Hàng × cột | Nội dung |
|---|---:|---|
| pv2105-inverter | 318.225 × 6 | một biến tần điện mặt trời |
| pv2105-environment | 171.648 × 2 | cảm biến môi trường cùng nhà máy |
| pv2107-electrical | 88.115 × 121 | các biến tần của một nhà máy, mỗi 5 phút |
| pv2107-irradiance | 531.019 × 2 | bức xạ |
| pv2107-meter | 240.062 × 2 | công tơ, mỗi 15 phút |
| pv9068-environment | 137.249 × 94 | nhiệt độ biến tần |
| pv9068-combiner | 137.249 × 49 | dòng và áp một chiều |
| pv9068-meter | 123.872 × 15 | công tơ ba pha |
| nso-loads-1min | 1.441 × 245 | tải trọng gió lên máng gương, thống kê từng phút |
| nso-loads-20hz | 100.000 × 77 | như trên, 20 Hz, 100.000 hàng đầu |
| nso-mast-20hz | 100.000 × 57 | cột đo gió, 20 Hz, 100.000 hàng đầu |
| noaa-ohare | 13.289 × 7 | trạm thời tiết sân bay O'Hare, 2023 |

- Tám bảng `pv` (PVDAQ) và ba bảng `nso` (Nevada Solar One): Open Energy Data Initiative, Bộ Năng lượng Mỹ / NREL, giấy phép CC BY 3.0 US.
- `noaa-ohare`: NOAA Integrated Surface Database, dùng tự do.
- **Lệch về điện mặt trời:** 8 trên 12 bảng. Chưa có rung máy, y tế hay dữ liệu nhà máy sản xuất.
- **Nguồn bị mạng của phiên làm việc chặn**, nên chưa xét: archive.ics.uci.edu, data.mendeley.com, www.ncei.noaa.gov, data.open-power-system-data.org, zenodo.org, huggingface.co, kaggle.com. Riêng `phm-datasets` trên S3 trả lỗi 403 từ chính nơi lưu.
- Bỏ dữ liệu địa chấn SCEDC vì giấy phép không cho chuyển nhượng, và OpenAQ vì giấy phép tuỳ từng nơi cấp.

## 6. Cách đo

- Máy ảo 4 nhân Xeon 2,6 GHz, 16 GB RAM, Linux. Một luồng. Tốc độ là lần nhanh nhất trong ba; lượt dài hơn 10 giây chỉ chạy một lần.
- Mọi công cụ khôi phục đúng từng bit, có kiểm.
- Pcodec 1.1.0, OpenZL 0.3.0, pyarrow 27.0.0, zstandard 0.26.0, ALP commit `31ca0ed`.
- **ALP** không có định dạng file, nên phần ghi ra đĩa là của [alp-shim.cpp](../../bench/alp-shim.cpp). Cột nguyên được đưa vào dưới dạng số thực.
- **OpenZL** nhận bảng qua file Parquet không nén, theo hướng dẫn của họ. Tốc độ lấy từ `zli benchmark`.
- **`pp`** là lệnh riêng nên thời gian gồm cả đọc và ghi file trong RAM; các thư viện chỉ tính trong bộ nhớ. Điều này bất lợi cho `pp`, nhất là với cột nhỏ.
- Cột nguyên được `pp` nén dưới dạng số thực 64-bit, vì `ts` chưa có đường cho int64.

Chạy lại:

```bash
python3 bench/bench-sensor.py fetch
```

```bash
python3 bench/bench-sensor.py run numbers.csv --alp alp-shim.so --zli zli
```

Số từng bảng: [bảng số](benchmark-261225-sensor-numbers.csv), [file CSV](benchmark-261225-sensor-csv.csv).
