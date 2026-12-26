# Giải `-x` của bảng cảm biến nhanh hơn

Ngày: 2026-12-27. Tiếp theo [bộ trộn lưới](benchmark-261226-2330-pied-piper-ts-mix-report.md), vốn làm giải `-x` chậm đi. Số từng bảng: [CSV](benchmark-261227-ts-x-restore.csv).

## Kết luận

**Giải 12 bảng gốc với 4 luồng nhanh gấp 3: 166,5 → 56,5 giây, tức 2,4 → 7,1 MB/s.** Archive không đổi một byte nào, nên cỡ file giữ nguyên và bản này và bản trước đọc được archive của nhau.

Như vậy giờ giải còn nhanh hơn cả trước khi có bộ trộn lưới (3,2 MB/s, đo một lượt).

Với một luồng, lợi ích nhỏ hơn nhiều: khoảng 1,3 lần, tính theo tổng thời gian CPU (205 → 155 giây).

## Từng bảng, 4 luồng

| Bảng | Trước, giây | Nay, giây | Nhanh gấp |
|---|---:|---:|---:|
| noaa-kord-2023 | 0,47 | 0,29 | **1,6** |
| pv2105-environment | 0,31 | 0,15 | **2,1** |
| nso-loads-1min | 0,91 | 0,25 | **3,6** |
| pv2107-meter | 0,69 | 0,62 | **1,1** |
| pv2107-irradiance | 1,85 | 1,29 | **1,4** |
| pv9068-meter | 10,81 | 6,24 | **1,7** |
| pv2105-inverter | 13,77 | 10,96 | **1,3** |
| nso-mast-20hz | 17,93 | 9,32 | **1,9** |
| pv9068-combiner | 30,60 | 9,40 | **3,3** |
| nso-loads-20hz | 13,70 | 3,72 | **3,7** |
| pv2107-electrical | 45,85 | 9,15 | **5,0** |
| pv9068-environment | 29,58 | 5,13 | **5,8** |

Mỗi bảng hai lượt, bản cũ và bản mới xen kẽ, lấy lượt nhanh hơn. Máy ảo 4 nhân có nhiễu.

Bảng có một cột nặng hơn hẳn các cột khác thì lợi ít, vì một cột vẫn phải giải tuần tự. `pv2107-meter` gần như chỉ có một cột, nên chỉ nhanh gấp 1,1.

## Đã làm gì

**1. Các cột chạy gối đầu. Đây là phần lợi lớn nhất.** Trước đây cột nào cần cột bên trái thì đợi cột đó giải xong trọn vẹn. Đo bằng 4 luồng, phần lớn bảng chỉ dùng được 1,0–1,1 nhân. Nay mỗi cột báo tiến độ sau mỗi 4.096 hàng và cột sau chạy theo ngay. Tương tự, khi file chỉ còn ít block hơn số luồng, luồng thừa được chia vào trong block; trước đây chúng ngồi không.

**2. Vòng lặp trong cùng viết riêng cho AVX2.** Bộ trộn, `cm` và bộ hồi quy số nguyên. Máy không có AVX2 chạy bản C thường và ra đúng cùng kết quả.

**3. Bỏ những việc không có tác dụng.**
- Bộ hồi quy thứ hai chỉ được tính khi cột thật sự dùng tới nó.
- Khi một bit gần như chắc chắn, bước học không làm trọng số đổi chút nào, và điều đó chứng minh được bằng số học. Với hai trong ba bảng đo riêng, 85–90% số lần học của `cm` là như vậy; ở bảng còn lại chỉ 5%.

## Điều không như dự đoán

Tôi tưởng phép tính là chỗ nghẽn, nhưng bản AVX2 đầu tiên của bộ trộn hầu như không nhanh hơn. Phần lớn thời gian là chờ bộ nhớ: mỗi lần tra bảng ngữ cảnh ở chỗ chưa có trong cache mất khoảng 140 ns trên máy này. Muốn nhanh hơn nữa với một luồng thì phải tra bộ nhớ ít đi, tức là đổi định dạng.

## Tác động phụ

- **Nén `-x` với 4 luồng nhanh hơn chút ít:** 12 bảng gốc 0,73 → 0,81 MB/s. Hai lần đo cách nhau vài giờ, mỗi lần một lượt, nên con số này kém chắc hơn phần giải.
- **File chỉ có một block được lợi nhiều hơn khi nén:** `skab-bom` 0,25 → 0,85 MB/s, `san-luc` 0,22 → 0,92, vì trước đây luồng thừa ngồi không.
- **Chế độ thường không đổi tốc độ** ngoài mức nhiễu, đo trên ba bảng.
- **RAM khi giải tăng ở vài bảng:** nhiều nhất từ 225 lên 394 MB với 4 luồng, vì nay các luồng cùng làm việc thật.

## Chưa làm: bỏ `cm` khỏi các cột

Phương pháp `cm` tốn khoảng 40 µs cho mỗi số (đo trước khi sửa), gấp khoảng 8 lần bộ trộn lưới. Ở `pv9068-meter`, 5 cột dùng nó chiếm hơn 80% thời gian giải. Thử bỏ nó ở hai bảng của tập A thì file to thêm 0,15%. Tôi không làm, vì như vậy là đổi cỡ file lấy tốc độ.

## Kiểm tra

- **Cùng archive:** 174 file (ts, văn bản, video, ảnh, zip, CSV, MP3), chế độ thường và `-x`, cùng 12 bảng gốc với `-x`, đều trùng từng byte với bản trước. Archive của bản trước giải đúng bằng bản mới.
- **Cùng kết quả ở mọi bản dựng:** gcc `-O0`, `-O2`, `-O3 -march=native`, clang `-O3` có gộp nhân-cộng, và bản không AVX2, đo trên 4 file.
- **125 test đạt**, thêm một test mới: bảng `-x` giải bằng 1, 2, 3 và 8 luồng, có và không có AVX2, cùng 150.000 lần so hai dạng của bộ hồi quy. Một nửa số archive bị phá của `ts` nay được giải bằng 4 luồng.
- **ASan và UBSan** chạy trên cả 5 bộ test. Lần đầu bắt được một lỗi chỉ số mảng trong mã mới: kết quả vẫn đúng nhưng chuẩn C không cho phép. Đã sửa và chạy lại sạch.
- **TSan** sạch khi giải 4 bảng bằng 2 và 4 luồng, và khi nén một bảng bằng 4 luồng.
- **Archive hỏng, nhiều luồng:** các cột chờ nhau là chỗ dễ sinh treo, nên phá riêng 658 archive bảng rồi giải bằng 2, 4 và 8 luồng, 16 cái trong số đó dưới TSan và 82 dưới ASan. Tất cả bị từ chối, không cái nào treo.
- **Fuzz:** `make test-fuzz` đạt. libFuzzer chạy 4 phút cho mỗi bộ trong 4 bộ, không tìm ra lỗi. Đây là lượt ngắn, chỉ để bắt lỗi do lần sửa này.
