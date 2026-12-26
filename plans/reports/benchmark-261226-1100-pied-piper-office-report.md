# Zip và docx thật: 272 file văn phòng

Ngày: 2026-12-26. Mục 2 của [ROADMAP](../../ROADMAP.md). Số từng file: [CSV](benchmark-261226-office.csv). Danh sách file có SHA-256: [office-corpus.json](../../bench/office-corpus.json).

## Kết luận

**`pp` nhỏ nhất trong các cách đã đo.** Trên 84 file giữ riêng, chỉ đo một lần sau khi chốt mã:

| Cách nén | Tổng (gốc 16.752.069) | Giảm |
|---|---:|---:|
| **`pp` mới** | **6.953.390** | **58,49%** |
| `pp` trước đợt này | 7.169.375 | 57,20% |
| preflate + Lepton + `zpaq -m5` | 8.694.434 | 48,10% |
| `xz -9e` | 14.025.056 | 16,28% |
| `zstd -19 --ultra` | 14.041.452 | 16,18% |

Mức cải thiện nằm ở file nhỏ. Tính trung bình nhân từng file, archive nhỏ hơn bản trước 21%. Tính trên tổng dung lượng chỉ nhỏ hơn 3%, vì file lớn chủ yếu là ảnh.

| Cỡ file | Số file | Trước | Nay | Đối thủ |
|---|---:|---:|---:|---:|
| dưới 50 KB | 55 | 63,90% | **71,68%** | 51,26% |
| 50–200 KB | 9 | 56,31% | **58,88%** | 49,57% |
| trên 200 KB | 20 | 56,45% | **56,88%** | 47,63% |

| Loại | Số file | Trước | Nay | Đối thủ |
|---|---:|---:|---:|---:|
| docx, docm | 30 | 40,56% | **43,08%** | 32,28% |
| xlsx, xlsm | 28 | 78,86% | **80,49%** | 68,81% |
| pptx, potx | 26 | 55,06% | **55,89%** | 46,02% |

- So với bản trước: 84/84 file nhỏ hơn.
- So với đối thủ: nhỏ hơn ở 83 file, **thua ở 1 file** (xem dưới).
- Cả 84 file khôi phục đúng từng byte.

## Mốc của ROADMAP

| Mốc | Đo được | |
|---|---|---|
| Ít nhất 20 file văn phòng thật | 272 (188 để chỉnh, 84 giữ riêng) | đạt |
| Phần đoán sai của 7-Zip dưới 4% cỡ luồng | 0,96% (`-mx9`), 2,11% (`-mx5`) | đạt |
| Archive docx 7,5 MB từng thất bại | **không có file đó để đo** | chưa đo được |

Archive 7,5 MB là file riêng của người dùng, không có trong repo. Thay vào đó tôi gom 83 docx công khai vào một zip 6.682.286 byte. Trong đó 55 docx thuộc tập dùng để chỉnh, nên đây không phải phép đo độc lập:

| Cách nén | Byte | Giảm |
|---|---:|---:|
| **`pp` mới** | **2.948.937** | **55,87%** |
| `pp` trước đợt này | 2.965.202 | 55,63% |
| preflate + Lepton + `zpaq -m5` | 3.456.751 | 48,27% |
| `xz -9e` | 6.643.108 | 0,59% |

Ở đây đợt này gần như không giúp thêm: docx đứng sau đã học được khuôn mẫu từ docx đứng trước. Nén mất 9 phút và giải mất 4 phút, một luồng, vì ruột bung ra 45 MB.

## Đã làm gì

**1. Đoán được 7-Zip, Zopfli và libdeflate.** Ba bộ nén này chọn đường tốn ít bit nhất qua cả block, khác hẳn cách tìm của zlib. `pp` giờ chạy lại đúng phép tính đó. Bốn file trong tập chỉnh được nén lại bằng từng công cụ:

| Bộ nén | Phần đoán sai, trước | Nay |
|---|---:|---:|
| 7-Zip `-mx9` | 3,1–6,4% | **0,96%** |
| 7-Zip `-mx5` | 3,2–6,2% | **2,11%** |
| Zopfli (advzip -4) | 3,2–7,8% | **1,32%** |
| libdeflate (advzip -3) | 3,1–6,0% | **0,71%** |

File do chính Word, Excel và các thư viện tạo ra vốn đã đoán gần trúng hết: phần sai chiếm 0,66% cỡ luồng trên tập chỉnh, nên phần này hầu như không đổi kết quả của chúng.

**2. Từ điển Office.** docx, xlsx và pptx nào cũng chép lại cùng một bộ theme, kiểu chữ và tên thẻ. `pp` mang sẵn phần chung đó, 18–30 KB cho mỗi loại, trích từ các thư viện nguồn mở ([ghi nguồn](../../THIRD_PARTY_NOTICES.md)). Không có đoạn nào lấy từ các file đem đo. Đây là phần lãi lớn nhất, và lý do file nhỏ hưởng nhiều nhất.

**3. Mô hình biết XML.** Khi đoán byte kế tiếp, mô hình biết đang ở thẻ nào, thuộc tính nào và lần trước cùng chỗ đó đã ghi gì. Sau một chỗ lệch, nó tiếp tục theo đoạn lặp cũ thay vì tìm lại từ đầu. TIFF, EMF và dữ liệu nhị phân trong file vẫn dùng mô hình cũ.

JPEG, PNG và zip không chứa file Office cho archive giống hệt trước, từng byte.

## Chỗ chưa tốt

- **Thua một file: ececapstonespring2012.pptx**, 100.266 so với 62.108. Các ảnh chụp màn hình trong đó bung từ 178 KB ra 15,7 MB, vượt giới hạn an toàn của `pp` (24 lần cỡ file cộng 4 MB) nên phần còn lại không được mở. Tôi chỉ thấy lỗi này trên tập giữ riêng nên không sửa trong đợt này; nó đã được ghi vào ROADMAP.
- **Chậm.** Tốc độ như bản trước: docx 38 KB mất khoảng 4,5 giây, xlsx 43 KB khoảng 0,9 giây, potx 618 KB khoảng 19 giây, giải lâu ngang nén. RAM 15–177 MB ở các file này. File rất nhỏ chậm hơn 0,1–0,5 giây vì phải đọc từ điển trước.
- **Bản `pp` cũ không giải được archive Office mới**; nó báo block hỏng. Bản mới vẫn giải được archive cũ, và có test giữ điều đó.
- **Dữ liệu chỉ từ một nguồn.** Cả 272 file lấy từ bộ test của Apache POI: phần lớn là file người dùng đính kèm khi báo lỗi, gồm cả file hỏng và file do công cụ khác tạo. Chúng đa dạng, nhưng không đại diện cho kho tài liệu của một công ty.
- **Đối thủ không có từ điển.** `zpaq` là bộ nén tổng quát, còn `pp` biết trước file Office trông ra sao. Đó là lợi thế có thật khi dùng, nhưng không có nghĩa mô hình của `pp` giỏi hơn chừng ấy.
- Chưa so với paq8px, cmix hay precomp.

## Cách đo

Các file ≥ 15.000 byte trong `poi-src-5.2.5`, bỏ trùng, chia theo SHA-256: khoảng một phần ba vào tập giữ riêng. Tập 188 file dùng để viết và chỉnh mã; trên tập này `pp` đi từ 58,59% lên 60,38%, và cả 188 file đều nhỏ hơn trước.

Đối thủ là một chuỗi tự ghép: preflate-rs 0.7.6 mở mọi luồng deflate, kể cả trong PNG và zip lồng nhau; Lepton nén JPEG; `zpaq -m5` nén gộp phần còn lại. Số của nó chưa tính phần khung cần để ghép lại, nên hơi có lợi cho nó. Lần đo đầu tôi quên mở PNG cho đối thủ và ra 39,0%; con số 48,10% là sau khi sửa. Một docx là file fuzz bị hỏng, zip không đọc được, nên đối thủ nén thẳng bằng `zpaq`.

Tôi đã dừng một lượt đo tập giữ riêng khi thấy hai file ở tập **chỉnh** lớn hơn trước, và chưa xem số nào của lượt đó. Sau khi sửa, tập giữ riêng được đo lại từ đầu với bản cuối.

```bash
python3 bench/bench-office.py -s hold -j 4 -o hold.csv
```

Công cụ tải nguồn POI, kiểm SHA-256 từng file, nén, giải và so sánh với `xz` và `zstd`.

## Kiểm thử

- Đủ bộ test: roundtrip 28, max 65, pack 12, csv 5, ts 8, đều đạt. `test-fuzz` không có crash.
- Bộ test pack chạy lại dưới ASan và UBSan: đạt.
- libFuzzer cho `zip` và archive, 10 phút mỗi loại với bản cuối: không lỗi.
- 254 archive của 127 file trong corpus cũ khớp hash (`make bench-max-check`); riêng bốn file chứa docx hoặc pptx có hash mới.
- 150 archive tạo bằng bản trước đều giải đúng bằng bản mới.
- gcc và clang cho archive giống hệt nhau trên bốn file thử.
