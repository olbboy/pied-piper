# `ts` giai đoạn 2, phần tách bảng ra cột

Ngày: 2026-12-26. Kế hoạch: [ba giai đoạn](../plan-261225-ts-three-stages.md). Chỉ làm phần tách cột; phần đoán chéo không làm. Số từng bảng: [CSV](benchmark-261226-ts-table.csv).

## Kết luận

**Đạt cả hai mốc.** Đưa cả bảng vào một file `.f64` nay nhỏ bằng nén từng cột, không phải tách tay nữa:

| Tập | Bảng | Gộp, trước | **Gộp, nay** | Từng cột | Gộp so với từng cột |
|---|---:|---:|---:|---:|---:|
| A, dùng để phát triển | 9 | 7.377.025 | **2.316.205** | 2.320.747 | −0,20% |
| B, đo sau khi chốt mã | 9 | 1.150.762 | **947.493** | 949.028 | −0,16% |
| 12 bảng gốc, đo một lần | 12 | 80.884.019 | **31.183.015** | 31.200.059 | −0,05% |

Trên 12 bảng, file gộp nhỏ đi 2,6 lần. Nó nhỏ hơn chút ít vì chỉ có một phần đầu file thay vì mỗi cột một phần.

| Tiêu chí | Ngưỡng | Đo được | |
|---|---|---|---|
| Bảng gộp so với tổng từng cột | không quá +2% | −0,20% / −0,16% / −0,05% | đạt |
| Giải nén, một luồng, tập A | ≥ 60 MB/s | 136–139 MB/s | đạt |

**Một bảng trượt khi xét riêng:** pv2107-meter không được nhận ra là bảng, nên lớn hơn nén từng cột 7,1%. Mốc đặt trên tổng nên vẫn đạt. Tôi không chỉnh theo nó, vì 12 bảng này chỉ dùng để báo cáo.

## Đã làm gì

1. **Dò số cột, tới 1.024.** Hai số cùng cột thường gần nhau. `pp` xem ba đoạn của file, so khoảng cách giữa các số cách nhau 1 tới 1.024 vị trí để ra vài phương án, rồi nén thử mỗi phương án một mẩu và giữ cách nhỏ nhất.
2. **Block theo hàng.** Trước đây mỗi block có 65.536 **số**, nên bảng 50 cột chỉ còn 1.300 hàng để học. Nay mỗi block có 65.536 **hàng**, tối đa 32 MB (64 MB với `-x`).
3. **Mỗi cột một lưới, một cách đoán, một mô hình riêng**, đúng như khi nằm ở file riêng.
4. **Chia cột cho các luồng.** Archive giống hệt nhau ở mọi số luồng.
5. **`-x` cũng tách cột**, mỗi cột tự chọn mô hình.

## 12 bảng gốc

| Bảng | Gộp, trước | Gộp, nay | Từng cột | Pcodec 8, từng cột |
|---|---:|---:|---:|---:|
| pv2105-inverter | 5.641.365 | **2.116.547** | 2.116.732 | 2.396.691 |
| pv2105-environment | 11.174 | **7.619** | 7.652 | 7.882 |
| pv2107-electrical | 10.867.320 | **8.331.672** | 8.341.899 | 10.745.968 |
| pv2107-irradiance | 435.626 | **387.959** | 387.971 | 595.361 |
| pv2107-meter | 141.716 | **141.716** | 132.309 | 280.713 |
| pv9068-environment | 7.271.728 | **2.501.762** | 2.500.818 | 4.041.419 |
| pv9068-combiner | 5.947.476 | **4.603.274** | 4.605.187 | 6.404.978 |
| pv9068-meter | 2.443.849 | **966.055** | 966.581 | 1.306.646 |
| nso-loads-1min | 1.816.009 | **888.559** | 897.862 | 999.666 |
| nso-loads-20hz | 29.117.011 | **3.424.711** | 3.427.431 | 4.480.580 |
| nso-mast-20hz | 17.076.550 | **7.774.453** | 7.776.705 | 6.480.428 |
| noaa-ohare | 114.195 | **38.688** | 38.912 | 62.550 |
| **Tổng** | 80.884.019 | **31.183.015** | 31.200.059 | 37.802.882 |

**`-x`, bảng gộp:** 41.743.299 byte trước, nay **28.213.208**, so với 28.203.203 khi nén từng cột (+0,04%). Riêng pv2107-meter +10,9%, cũng vì bị bỏ sót khi dò cột.

## Dò cột có đáng tin không

| Phép thử | Kết quả |
|---|---|
| Tập A và B, 18 bảng | đúng cả 18 |
| 129 cột đơn của tập A | không cột nào bị nhầm là bảng; archive trùng từng byte với giai đoạn 1 |
| 216 bảng cắt ngẫu nhiên từ tập A (2–49 cột, 200–30.000 hàng) | tốn thêm 0,00–0,01% so với biết trước số cột |
| 12 bảng gốc | 1 bảng bị bỏ sót |

## Cái giá

- **RAM tăng khi file là bảng nhiều cột.** Bảng 39 cột, 1 GB: 31 MB với một luồng, 106 MB với bốn, 140 MB với 16. Trước đây khoảng 11–14 MB. File một cột vẫn như cũ. RAM vẫn không tăng theo cỡ file.
- **Thêm vài chục mili giây để dò**, tới 44 ms ở tập A; cột đơn mất khoảng 2–5 ms.
- **`pp` cũ không đọc được archive bảng mới**, và báo lỗi chứ không trả dữ liệu sai. Archive của các đời trước vẫn giải được, có file mẫu trong bộ test cho cả ba đời.

## Kiểm chứng

| Việc | Kết quả |
|---|---|
| Bộ test | 116 đạt; bộ `ts` và khứ hồi đạt cả dưới ASan và UBSan |
| Archive bị phá | 1.072 archive, không cái nào cho output sai |
| Fuzz theo độ phủ | 4 phút × 3 bộ, máy này: không lỗi. CI tìm ra một lỗi ở codec CSV, xem dưới |
| Tranh chấp giữa các luồng | sạch dưới ThreadSanitizer (clang), nén và giải, thường và `-x` |
| Hash đã công bố | 4 dòng telemetry nhiều cột đổi, đều nhỏ hơn |

### Lỗi tìm thấy ở codec CSV

Fuzz trên CI dừng ở `src/codec_csv.c`: bộ giải nhận số bit dịch tới 63 từ file, trong khi bộ nén không bao giờ ghi quá 43. Với archive bị phá, phép dịch tràn, là phép tính không xác định trong C. Archive do `pp` tạo ra không bị ảnh hưởng. Lỗi có từ codec CSV hôm trước, không do phần tách cột.

Đã sửa: `pp` từ chối archive như vậy. File dựng lại lỗi nằm ở `tests/fuzz/found/csv-shift.pp` và được chạy trong `make test`.

## Tiếp theo

- **pv2107-meter:** cần một bảng khác có cùng kiểu lỗi để sửa mà không phải nhìn vào 12 bảng.
- **Đoán chéo và giai đoạn 3** chưa làm, chờ quyết định.
