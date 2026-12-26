# `ts` giai đoạn 2, phần đoán chéo giữa các cột

Ngày: 2026-12-26. Kế hoạch: [ba giai đoạn](../plan-261225-ts-three-stages.md). Số từng bảng: [CSV](benchmark-261226-ts-join.csv).

## Kết luận

**Trượt một mốc: tập A đạt, tập B không.** Kế hoạch đòi cả hai. Chủ dự án đã xem số đo và quyết định giữ, ngày 26/12/2026.

| Tập | Bảng | Trước | Nay | Thay đổi | Mốc | |
|---|---:|---:|---:|---:|---:|---|
| A, dùng để phát triển | 9 | 2.316.205 | 2.163.955 | **−6,57%** | ≤ −3% | đạt |
| B, đo sau khi chốt mã | 9 | 947.493 | 938.333 | **−0,97%** | ≤ −2% | **trượt** |
| 12 bảng gốc, đo một lần | 12 | 31.183.015 | 26.559.942 | **−14,83%** | không đặt | |

Không bảng nào trong 30 bảng lớn lên. Tốc độ giải đạt mốc 60 MB/s; nén thì chậm đi khoảng một nửa.

**Vì sao trượt ở B:** ba trên chín bảng chỉ có một cột nên không có gì để đoán chéo, và ba bảng máy thở (71% dung lượng) chỉ giảm 0,5–0,6%. Tôi không chỉnh gì theo tập này.

## 12 bảng gốc

| Bảng | Trước | Nay | | Pcodec 8, từng cột |
|---|---:|---:|---:|---:|
| pv2105-inverter | 2.116.547 | **2.107.917** | −0,4% | 2.396.691 |
| pv2105-environment | 7.619 | **7.619** | 0 | 7.882 |
| pv2107-electrical | 8.331.672 | **7.591.464** | −8,9% | 10.745.968 |
| pv2107-irradiance | 387.959 | **387.952** | 0 | 595.361 |
| pv2107-meter | 141.716 | **141.716** | 0 | 280.713 |
| pv9068-environment | 2.501.762 | **1.512.309** | −39,6% | 4.041.419 |
| pv9068-combiner | 4.603.274 | **4.063.407** | −11,7% | 6.404.978 |
| pv9068-meter | 966.055 | **899.575** | −6,9% | 1.306.646 |
| nso-loads-1min | 888.559 | **861.748** | −3,0% | 999.666 |
| nso-loads-20hz | 3.424.711 | **2.428.404** | −29,1% | 4.480.580 |
| nso-mast-20hz | 7.774.453 | 6.519.852 | −16,1% | **6.480.428** |
| noaa-ohare | 38.688 | **37.979** | −1,8% | 62.550 |
| **Tổng** | 31.183.015 | **26.559.942** | −14,8% | 37.802.882 |

nso-mast-20hz từng thua Pcodec 20%, nay thua 0,6%. Phần lớn mức giảm đến từ ba bảng: nso-mast-20hz, nso-loads-20hz và pv9068-environment.

## Tập A và B

| Bảng | Trước | Nay | |
|---|---:|---:|---:|
| A: dong-ho-gia-toc | 214.451 | 214.150 | −0,1% |
| A: dong-ho-nhiet | 20.512 | 19.647 | −4,2% |
| A: dunes-gio-1min | 308.399 | 274.254 | −11,1% |
| A: eeg-muse | 160.302 | 148.568 | −7,3% |
| A: gia-toc-4-vi-tri | 1.094.449 | 1.068.800 | −2,3% |
| A: nab-may-nhiet, nab-phong-nhiet | 108.166 | 108.166 | 0 |
| A: san-luc | 193.906 | 116.268 | −40,0% |
| A: skab-bom | 216.020 | 214.102 | −0,9% |
| B: cpap, ba bảng | 675.865 | 671.785 | −0,6% |
| B: gsod-ohare | 83.609 | 80.341 | −3,9% |
| B: pvdaq, hai bảng | 50.148 | 48.336 | −3,6% |
| B: wearable, ba bảng một cột | 137.871 | 137.871 | 0 |

- **Riêng san-luc chiếm nửa phần lãi của tập A.** Bỏ bảng này thì tập A còn giảm 3,5%.
- **Phần của cột khác:** nếu không cho dùng cột khác, cùng mã này chỉ giảm 1,23% trên tập A. Còn lại 5,3 điểm là nhờ đoán chéo.
- **`-x`:** tập A 2.292.853 → 2.153.448 (−6,1%). 12 bảng gốc 28.213.208 → 24.930.014 (−11,6%), đo sau khi đã quyết định giữ. Không bảng nào lớn lên so với `-x` trước đây.
- **`-x` không luôn nhỏ hơn chế độ thường:** ở pv2107-electrical nó ra 7.619.237 byte, lớn hơn 0,4%. **Đã sửa cùng ngày** ([báo cáo](benchmark-261226-1700-pied-piper-ts-parts-report.md)). Mười một bảng kia nhỏ hơn chế độ thường 0,3–15%.

## Đã làm gì

Mỗi cột trong bảng có thêm ba cách mã hoá. Bộ nén vẫn nén theo cách cũ, rồi giữ cách nhỏ hơn cho từng cột.

1. **Tổng có trọng số** của chính cột đó (16 hiệu số gần nhất) và của các cột bên trái. Trọng số là số nguyên, nằm trong archive.
2. **Cột dẫn xuất:** tích, thương hoặc độ dài vector của hai cột bên trái. Ví dụ ba cột gió của dunes-gio bằng đúng từng bit căn(u² + v²), nên từ khoảng 9.400 byte còn dưới 70 byte mỗi cột.
3. **Động cùng lúc:** khi các cột bên cạnh đang biến động mạnh, bộ mã hoá chuẩn bị sẵn cho số lớn.

Bộ nén và bộ giải dựng dự đoán bằng cùng một hàm, từ cùng một phần đầu đã ghi ra.

## Cái giá

| Một luồng, MB/s | Nén trước | Nén nay | Giải trước | Giải nay |
|---|---:|---:|---:|---:|
| gia-toc-4-vi-tri | 78 | 31 | 130 | 113 |
| dong-ho-gia-toc | 55 | 34 | 171 | 162 |
| eeg-muse | 41 | 14 | 178 | 127 |
| san-luc | 36 | 22 | 105 | 107 |
| dunes-gio-1min | 9,8 | 3,7 | 50 | 58 |
| **Cả tập A** | 47 | **22** | 135 | **119** |

- **Đã lấy lại một phần:** cùng ngày, nén tập A lên 32 MB/s ([báo cáo](benchmark-261226-1900-pied-piper-ts-speed-report.md)).
- **Giải nhiều luồng:** cột sau phải chờ cột trước, nên lợi ít hơn khi có nhiều quan hệ. san-luc với bốn luồng: 205 MB/s trước, nay 101.
- **RAM:** bảng 39 cột, 257 MB: giải 28 MB với một luồng (trước 27), 96 MB với bốn (trước 90). Nén 38 MB và 131 MB (trước 32 và 110). Bảng 1 GB cũng vậy: 37 và 130 MB.
- **Khoảng 1.000 dòng mã C mới.**
- **`pp` cũ không giải được archive bảng mới**, và báo lỗi. Archive cũ vẫn giải được, có mẫu trong bộ test.

File một cột không đổi.

## Kiểm chứng

| Việc | Kết quả |
|---|---|
| Khôi phục | cả 30 bảng đúng từng bit; tập A và 12 bảng gốc đúng cả với `-x` |
| Bộ test | đủ 5 bộ đều đạt; bộ `ts` đạt cả dưới ASan và UBSan |
| Archive bị phá | 480 archive `ts`, không cái nào cho output sai |
| Fuzz theo độ phủ | 7 phút × 3 bộ: không lỗi, sau khi thêm mẫu đi vào đúng phần mã mới |
| Tranh chấp giữa các luồng | sạch dưới ThreadSanitizer |
| Trình biên dịch | gcc, clang và bản dùng lệnh FMA cho archive giống hệt nhau trên tập A |
| Hash đã công bố | 254 archive không đổi |

Sau khi đo có một thay đổi nhỏ để fuzz chạm tới mã mới: cách 3 được thử từ 128 hàng thay vì 256. Tập A và B đo lại không đổi byte nào; 12 bảng không đo lại, vì chúng chỉ được đo một lần.

Lượt fuzz đầu tiên cũng sạch nhưng không có giá trị cho phần này: mẫu khởi đầu ngắn hơn 128 hàng nên hầu như không chạm tới mã mới.

## Quyết định: giữ

Hai lựa chọn khi đó:

1. **Giữ.** Lãi 14,8% trên 12 bảng nhà máy, là loại dữ liệu codec này nhắm tới. Đổi lại nén chậm hơn, và mốc B thừa nhận là trượt.
2. **Bỏ**, đúng theo quy tắc của kế hoạch.

Lý do giữ: tập B nhỏ, ba bảng trong đó không có gì để đoán chéo, và 12 bảng kia cũng chưa từng dùng để chỉnh. Mốc 2% trên tập B vẫn ghi là trượt; đừng trích con số 14,8% mà bỏ qua 1,0%.
