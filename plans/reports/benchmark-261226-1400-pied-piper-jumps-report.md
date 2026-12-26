# File Office nhiều ảnh chụp màn hình: hết thua

Ngày: 2026-12-26. Tiếp theo [báo cáo file văn phòng](benchmark-261226-1100-pied-piper-office-report.md), nơi `pp` thua đúng một trong 84 file.

## Kết luận

| ececapstonespring2012.pptx (gốc 178.541) | Byte | Nén, giải (một luồng) |
|---|---:|---:|
| **`pp` nay** | **37.000** | 10,6 giây, 10,6 giây |
| `pp` trước | 100.266 | 25,7 giây, 23,7 giây |
| preflate + Lepton + `zpaq -m5` | 62.108 | |

| Tập | File | Trước | Nay | Đối thủ |
|---|---:|---:|---:|---:|
| `hold` (gốc 16.752.069) | 84 | 58,49% | **59,06%** | 48,10% |
| `tune` (gốc 29.476.855) | 188 | 60,38% | **60,62%** | – |
| Zip 83 docx (gốc 6.682.286) | 1 | 55,87% | **55,88%** | 48,27% |

**`pp` nay nhỏ hơn đối thủ ở cả 84 file.** Số từng file: [CSV](benchmark-261226-office-jumps.csv).

Ở file khác thay đổi rất nhỏ. Trong `hold`, 44 file nhỏ hơn và 29 file lớn hơn, nhiều nhất 0,33%. Trong `tune`, file lớn thêm nhiều nhất là bug65649.docx, 1,5%; một file khác từng bị giới hạn chặn, bug65228.pptx, giảm từ 154.692 xuống 98.831 byte.

**Tốc độ:** file có nhiều đoạn lặp dài nhanh hơn. Zip 83 docx nén mất khoảng 4 phút, trước là khoảng 9 phút; hai số này đo lúc máy còn chạy việc khác nên chỉ để tham khảo. File nhỏ không đổi. File trước đây bị chặn thì có thể chậm đi, vì nay có thêm nhiều thứ để mở.

## Vì sao trước đây thua

Ảnh chụp màn hình gần như toàn vùng một màu, nên ảnh trong file này bung từ 178 KB ra 15,7 MB. Mô hình của `pp` tốn khoảng 5 µs cho mỗi byte, vì vậy có một giới hạn: bung tối đa 24 lần cỡ file cộng 4 MB, để file độc không bắt máy chạy mãi. File này chạm giới hạn, nên các ảnh còn lại không được mở.

## Đã làm gì

**Nhảy qua đoạn lặp.** Khi một đoạn đã lặp lại đúng 1.600 byte, `pp` ghi một con số cho biết nó còn lặp tiếp bao xa, rồi chép cả đoạn đó mà không chạy mô hình. Chép tốn khoảng 5 ns mỗi byte thay vì 5 µs.

**Tách giới hạn làm hai:**

| | Trước | Nay |
|---|---|---|
| Phần phải chạy qua mô hình | 25 lần cỡ file + 4 MB | **không đổi** |
| Phần đi qua bộ tìm đường kiểu 7-Zip | như trên | **không đổi** |
| Tổng số byte bung ra | như trên | 128 lần cỡ file + 16 MB |
| Trần tuyệt đối | 256 MB | **không đổi** |

Vì phần tốn thời gian vẫn giữ trần cũ, file độc chỉ có thể làm bộ giải lâu thêm vài giây mỗi block, là thời gian chép và tính checksum cho 256 MB. Đổi lại, file nhỏ có thể đòi nhiều RAM hơn trước; mức cao nhất của một block thì như cũ.

## Tương thích

- Archive tạo bằng hai thế hệ trước đều giải đúng: 45 file mỗi bản, và cả hai có mẫu trong bộ test.
- JPEG, PNG và zip không chứa file Office cho archive giống hệt trước, trừ khi chúng bung quá giới hạn cũ. Trước đây các file đó không được mở hết.
- **Bản `pp` cũ, kể cả bản sáng 26/12, không giải được archive Office mới.**

## Lỗi gặp trong lúc làm

Bản đầu tiên giải sai 3 trong 178 file của tập chỉnh. Khi đoạn nhảy kết thúc đúng ranh giới hai thành phần, bộ nén nhìn vào một byte mà bộ giải chưa có. `pp` mặc định đọc lại archive trước khi báo xong nên người dùng sẽ thấy báo lỗi chứ không mất dữ liệu, nhưng đó vẫn là lỗi. Đã sửa, và thêm `tests/segs.c`: 60 bộ dữ liệu ngẫu nhiên, giải vào vùng nhớ chứa rác. Nó bắt lỗi này ở 10 trên 60 bộ khi chạy với mã chưa sửa.

## Giới hạn của phép đo

- Tập giữ riêng nay **đã được dùng lần hai**: nguyên nhân thua được tìm ra từ một file trong đó. Vì vậy số mới không còn độc lập như lần đầu. Ngưỡng 1.600 được chọn trên 18 file của tập chỉnh cộng chính file bị thua.
- Vẫn chỉ có một nguồn file (Apache POI).

## Kiểm thử

- Đủ bộ test: roundtrip 28, max 65, pack 14, csv 5, ts 8, đều đạt; pack chạy lại dưới ASan và UBSan.
- 272 file của `tune` và `hold` cùng zip 83 docx đều được giải và so với bản gốc.
- libFuzzer cho `zip`, archive và khứ hồi, 400 giây mỗi loại: không lỗi.
- gcc và clang cho archive giống nhau trên bốn file thử.
