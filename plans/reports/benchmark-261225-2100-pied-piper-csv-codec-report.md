# Codec CSV theo cột trong `-x`

Ngày: 2026-12-25. Theo quyết định sau bước 3: giữ CSV là văn bản, xếp theo cột, dùng mô hình của `-x`.

## Kết luận

| Câu hỏi | Trả lời |
|---|---|
| Có nhỏ hơn `pp -x` cũ không? | **Có, trên cả 23 file đã đo**, từ 5% đến 57% |
| So với `xz -9e` và `zstd -19`? | **Nhỏ hơn trên cả 16 file so sánh và giữ riêng**; trên tổng nhỏ hơn `xz` 53–59% |
| So với OpenZL có huấn luyện? | Nhỏ hơn 25% trên tổng 6 file, thắng cả 6 |
| Khôi phục đúng từng byte? | Có, mọi file đo và 28 kiểu bảng lạ tự sinh |
| Tốc độ? | Khoảng 0,2–1 MB/s, vẫn chậm, nhưng gần gấp đôi `pp -x` cũ trên CSV |

## 1. Sáu file so sánh, 66 MB

Cùng file, cùng máy và cách đo như [báo cáo bước 3](benchmark-261225-2000-pied-piper-real-sensor-data-report.md). Tốc độ một luồng.

| Công cụ | Byte | Tỉ lệ | Nén MB/s | Giải MB/s |
|---|---:|---:|---:|---:|
| **`pp -x -b 64`, mới** | **2.923.466** | **22,70** | 0,39 | 0,38 |
| **`pp -x`, mới** | **3.031.539** | **21,89** | 0,36 | 0,44 |
| `pp -x -b 64`, cũ | 3.744.791 | 17,72 | 0,17 | 0,19 |
| `pp -x`, cũ | 3.870.414 | 17,15 | 0,19 | 0,20 |
| OpenZL, profile CSV, có huấn luyện | 4.045.231 | 16,41 | 42 | 213 |
| `xz -9e` | 7.072.144 | 9,38 | 0,65 | 98 |
| `zstd -19` | 7.844.740 | 8,46 | 1,0 | 608 |

Từng file, byte:

| File | `xz -9e` | `zstd -19` | OpenZL huấn luyện | `pp -x` cũ | `pp -x` mới | Nhỏ hơn cũ |
|---|---:|---:|---:|---:|---:|---:|
| pv2105-inverter | 3.293.384 | 3.484.229 | 1.771.822 | 1.885.393 | **1.560.229** | 17% |
| pv2105-environment | 34.724 | 97.773 | 8.424 | 9.694 | **6.983** | 28% |
| pv2107-irradiance | 1.070.304 | 1.363.292 | 522.437 | 475.272 | **390.422** | 18% |
| pv2107-meter | 437.380 | 501.207 | 155.822 | 157.314 | **112.682** | 28% |
| pv9068-meter | 1.693.824 | 1.813.252 | 1.067.255 | 1.004.571 | **695.328** | 31% |
| noaa-ohare | 542.528 | 584.987 | 519.471 | 338.170 | **265.895** | 21% |

## 2. Ba file lớn, 172 MB

Bước 3 chưa đo ba file này ở dạng văn bản. Chỉ đo dung lượng, vì chạy ba file cùng lúc.

| File | `xz -9e` | `zstd -19` | `pp -x` cũ | `pp -x` mới | Nhỏ hơn cũ |
|---|---:|---:|---:|---:|---:|
| pv2107-electrical | 12.562.008 | 13.240.207 | 8.683.959 | **6.306.152** | 27% |
| pv9068-combiner | 6.164.428 | 6.756.963 | 3.811.597 | **2.836.850** | 26% |
| pv9068-environment | 3.071.008 | 3.643.211 | 3.077.197 | **1.316.147** | 57% |

Cả chín file, 238 MB: 13.490.688 byte, so với 19.443.167 của bản cũ (−31%) và 28.869.588 của `xz` (−53%).

## 3. Bảy file giữ riêng, 21 MB

Codec chưa hề thấy các file này lúc tinh chỉnh, và chỉ một phần cùng loại dữ liệu với tập phát triển.

| File | Nội dung | `xz -9e` | `zstd -19` | `pp -x` cũ | `pp -x` mới | Nhỏ hơn cũ |
|---|---|---:|---:|---:|---:|---:|
| accel | gia tốc 4 vị trí trên người | 771.744 | 818.464 | 493.562 | **312.486** | 37% |
| sway | sàn đo lực | 429.228 | 550.534 | 324.617 | **188.511** | 42% |
| wear-acc | gia tốc đồng hồ đeo tay | 328.468 | 364.201 | 134.967 | **105.801** | 22% |
| wear-temp | nhiệt độ da | 98.564 | 160.834 | 15.107 | **8.881** | 41% |
| eeg | điện não | 167.396 | 176.147 | 113.107 | **75.685** | 33% |
| skab | bơm nước | 175.640 | 192.706 | 120.487 | **97.517** | 19% |
| nab | nhiệt độ máy công nghiệp | 137.996 | 146.507 | 86.470 | **82.281** | 5% |
| **Tổng** | | 2.109.036 | 2.409.393 | 1.288.317 | **871.162** | 32% |

## 4. CSV hay số?

Năm file mặt trời có cả hai dạng:

| Cách nén | Byte |
|---|---:|
| **CSV nguyên văn, `pp -x` mới** | **2.765.644** |
| Số nhị phân, OpenZL có huấn luyện | 3.257.542 |
| CSV nguyên văn, `pp -x` cũ | 3.532.244 |
| Số nhị phân, Pcodec mức 12 | 4.420.404 |

Giữ nguyên CSV cho file nhỏ hơn mọi cách nén số đã thử, mà vẫn khôi phục được cách viết gốc. Đổi lại, giải nén chậm hơn hàng trăm tới hàng nghìn lần.

## 5. Điều gì có lãi, điều gì không

- **Quan hệ giữa các cột:** tự nhận ra công suất = áp × dòng. Riêng cột công suất ở file phát triển d4 giảm từ 2.707 xuống 2.213 byte.
- **Nhìn cùng giờ hôm trước:** cùng thay đổi khác giúp d1 giảm 2,6%, các file khác gần như không đổi.
- **Bớt ngữ cảnh:** bỏ 7 trong 24 ngữ cảnh mà file không lớn lên, nên giữ 17.
- **Chỉnh tốc độ học:** chín biến thể đều lệch dưới 0,2%, không đáng theo đuổi.

## 6. Giới hạn

- **Chậm:** 0,2–1 MB/s ở đa số file, cả hai chiều. Chỉ nhanh hơn khi bảng rất đều (7–11 MB/s ở pv2105-environment).
- **Tốn RAM hơn:** tới khoảng 20–25 lần cỡ block khi nén bảng toàn ô rất ngắn (ước tính từ mã). Với block mặc định 4 MB là khoảng 100 MB mỗi luồng.
- **Cần `pp` mới để giải.** Bản cũ báo block hỏng, không cho ra dữ liệu sai.
- **CSV có xuống dòng bên trong ô** ở quá nhiều hàng thì không được nhận là bảng, và nén như cũ.
- **Không có `-x` thì chưa có gì thay đổi:** `pp` thường vẫn thua `xz` và `zstd -19` trên CSV.
- **Dữ liệu lệch về điện mặt trời:** 8 trên 9 file so sánh.

## 7. Kiểm tra

- 108 test đạt: 103 cũ và 5 mới. 5 test mới gồm 28 kiểu bảng (CRLF, ngoặc kép, hàng lệch, ngày sai, số quá lớn, block cắt giữa hàng) và 240 archive bị phá.
- Sanitizer không báo lỗi. Fuzz 10 phút trên ba bộ, có thêm mồi CSV, không thấy lỗi. CI đạt cả 5 job.
- gcc và clang cho archive trùng hash trên 3 file thử.
- Trong corpus cũ không file nào bị nhận nhầm là bảng, nên archive của chúng không đổi.

## 8. Cách đo và nguồn

- Tập phát triển là 7 file khác, cắt còn tối đa 4 MB: PVDAQ hệ thống 7333, 9069, 10 và danh mục hệ thống (OEDI), NOAA sân bay Los Angeles 2022, GHCN trạm USW00094822. Trên chúng codec nhỏ hơn bản cũ 17–38%.
- Ngoại lệ cần nói rõ: ở bước 3 tôi đã thử ý tưởng xếp theo cột bằng script trên pv2105-inverter và pv2107-meter. Codec không được chỉnh theo hai file này.
- File giữ riêng: SKAB (`anomaly-free`), NAB (`machine_temperature_system_failure`), và bốn bộ PhysioNet liệt kê trong [kế hoạch `ts`](../plan-261225-ts-three-stages.md); mỗi file lấy tối đa 4 MB đầu.
- Trong một phần lượt đo tốc độ, bộ test chạy trên một nhân khác, nên số tốc độ có thể hơi thấp.

Số từng file: [benchmark-261225-csv-codec.csv](benchmark-261225-csv-codec.csv).
