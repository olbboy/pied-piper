# JPEG, zip và fuzz theo độ phủ

Ngày: 2026-12-25. Làm ba mục đầu trong [ROADMAP](../../ROADMAP.md) khi đó: JPEG, deflate, và an toàn với file lạ.

## Tóm tắt

| Mục | Mốc đặt ra | Kết quả |
|---|---|---|
| JPEG | nhỏ hơn Lepton trên cùng 54 ảnh; ảnh hỏng vẫn khôi phục đúng | **đạt**: giảm 22,19%, Lepton 18,30%; thắng cả 54 ảnh |
| Zip, docx, PNG | có lãi trên archive docx 7,5 MB từng thất bại | có lãi rõ trên 8 file đo được (giảm 56,83%), nhưng **file 7,5 MB đó chưa đo lại** vì không có trong tay |
| Fuzz theo độ phủ | chạy tới khi độ phủ ngừng tăng, đưa vào CI | có `make fuzz` và CI; **tìm ra và sửa bốn lỗi có từ trước**; độ phủ của bộ mới vẫn còn nhích lên |

Cái giá vẫn là tốc độ, và với zip thì tính theo dữ liệu **đã bung**: một docx 38 KB bung ra 917 KB mất 5 giây cho mỗi chiều.

## 1. JPEG

| Bộ ảnh | File | Gốc | `pp -k jpg` | Lepton | JPEG XL `-e 9` | `pp -k lz` |
|---|---:|---:|---:|---:|---:|---:|
| Scratch (54 ảnh của mốc) | 54 | 3.858.462 | **3.002.450** (22,19%) | 3.152.545 (18,30%) | 3.237.957 (16,08%) | 2,87% |
| endless-sky | 18 | 1.553.695 | **1.232.426** (20,68%) | 1.316.916 (15,24%) | 1.322.241 (14,90%) | 0,99% |

Lepton là crate `lepton_jpeg` 0.5.9, JPEG XL là `cjxl` 0.7.0. Số của `pp` tính cả khung archive.

**Cả hai bộ đều không dùng để tinh chỉnh.** Mọi hằng số được chỉnh trên 19 ảnh khác. 12 ảnh trong đó cũng từ endless-sky, nên bộ thứ hai cùng nguồn với tập chỉnh dù không trùng ảnh nào; bộ Scratch thì độc lập hoàn toàn.

### Tốc độ

Đo riêng lúc máy rảnh (Xeon 2,6 GHz), trên đúng 54 ảnh, một luồng, file đọc từ bộ nhớ:

| | Giảm | Nén | Giải nén |
|---|---:|---:|---:|
| `pp -k jpg` | **22,19%** | 0,205 MB/s | 0,214 MB/s |
| Lepton | 18,30% | **7,85 MB/s** | **8,09 MB/s** |

`pp` nhỏ hơn ở cả 54 ảnh và **chậm hơn khoảng 38 lần**. Ảnh lâu nhất trong bộ mất 1,1 giây. Số của `pp` là một lượt chạy, tính cả đọc và ghi file; số của Lepton là lần nhanh nhất trong ba, chỉ tính trong bộ nhớ. Chi tiết từng ảnh: [CSV](benchmark-261225-jpeg-speed.csv).

### Ảnh cụt và hỏng

`make test` có các JPEG tự sinh bị cắt cụt và bị phá, tất cả khôi phục đúng từng byte. Ngoài ra, mỗi ảnh trong 54 ảnh trên được làm hỏng theo ba cách, ở chỗ ngẫu nhiên: cắt cụt, lật một bit, xoá trắng 512 byte. Cả 162 file khôi phục đúng, và vẫn giảm 20,63%.

### Cách làm

Tháo lớp Huffman lấy hệ số DCT, mã hoá lại bằng mô hình trộn, khi giải thì dựng lại đúng luồng Huffman. Ba phần tạo ra khác biệt so với Lepton:

- **Dự đoán có dấu bằng bình phương tối thiểu.** Mỗi vị trí tần số có một bộ khớp 12 đầu vào: bốn khối lân cận, độ liên tục qua hai biên khối, độ sáng ở cùng chỗ (thu về lưới của kênh màu), và kênh màu thứ nhất khi mã hoá kênh thứ hai.
- **Trộn 16 context cho độ lớn và 12 cho dấu**, thay vì chọn một.
- **Hệ số DC đi sau cùng**, khi mọi thứ khác trong khối đã biết.

Nhận baseline và progressive, mọi kiểu lấy mẫu, 1–4 kênh, restart marker. Bộ đọc cho biết dựng lại đúng được tới byte nào; phần sau đó, nếu ảnh hỏng, đi qua đường mã hoá byte thường.

Đã thử và bỏ: tăng từ 16 lên 24 context cho file **lớn hơn**; dùng bình phương tối thiểu cho độ lớn chỉ thêm 0,04%.

## 2. Zip, docx, gzip, PNG

| File | Gốc | `pp -k zip` | preflate + `zpaq -m5` | `zpaq -m5` thẳng |
|---|---:|---:|---:|---:|
| docx mẫu của python-docx | 38.116 | **10.144** | 13.821 | 36.218 |
| pptx mẫu của python-pptx | 34.030 | **6.358** | 9.912 | 24.218 |
| python-docx (`.whl`) | 252.987 | **93.678** | 140.919 | 240.668 |
| python-pptx (`.whl`) | 472.788 | **192.126** | 346.302 | 463.940 |
| 4 ảnh PNG | 223.685 | **138.742** | 160.576 | 226.453 |
| **Tổng** | 1.021.606 | **441.048** | 671.530 | 991.497 |

Cột giữa là đối thủ công bằng hơn: tháo deflate bằng `preflate-rs` 0.7.6, nén nội dung bằng `zpaq -m5`, cộng phần sửa sai. Nó chưa phải một công cụ hoàn chỉnh (không tính khung ghép lại), và không mở zip lồng trong `.whl`; `pp` thì có.

### Một docx thật

Đo sau khi codec đã xong, trên một tài liệu thật do người dùng cung cấp: docx được macOS nén thêm một lớp zip. File là tài liệu riêng nên không nằm trong corpus, và **người khác không kiểm lại được** hai dòng này.

| File | Gốc | `pp` tự chọn codec | preflate + `zpaq -m5` | `pp -x` bản trước | `zstd -19 --ultra` |
|---|---:|---:|---:|---:|---:|
| zip chứa docx | 23.060 | **11.336** (50,8%) | 14.729 (36,1%) | 22.926 (0,6%) | 22.838 (1,0%) |
| docx bên trong | 31.595 | **10.891** (65,5%) | 14.672 (53,6%) | 21.990 (30,4%) | 21.988 (30,4%) |

Phần ghi thêm để dựng lại các luồng deflate của docx là khoảng 500 byte, tức gần như toàn bộ archive là nội dung. `preflate` cần 1.166 byte cho cùng việc đó. Nén mất khoảng 4 giây kể cả tự kiểm, giải 2 giây, 24 MB RAM. Cả hai khôi phục khớp SHA-256.

### Cách làm

Bên giải đã có nội dung, nên chỉ cần biết bộ nén gốc đã **chọn** gì. `codec_dfl` chạy lại đúng cách tìm của zlib (chín mức, hai cỡ bảng băm, lazy matching) và chỉ ghi chỗ luồng thật khác đi:

| Bộ nén gốc, file 510 KB | Luồng deflate | Phần phải ghi thêm |
|---|---:|---:|
| zlib mức 1–7 và 9 | 230–250 KB | **7–8 byte** |
| gzip -6, -9, Info-ZIP | 231 KB | 21–23 byte |
| gzip -1 | 251 KB | 4.941 byte |
| libdeflate -6 | 228 KB | 5.976 byte |
| Zopfli | 221 KB | 13.392 byte |
| 7-Zip -mx9 | 221 KB | 14.112 byte |

`codec_pack` tìm JPEG và luồng deflate ở bất cứ đâu trong block, tháo tới 6 lớp: ảnh trong docx, thumbnail trong EXIF, zip trong zip. Mọi thứ còn lại gộp thành **một** văn bản, nên phần giống nhau giữa các file con được dùng chung. CRC, kích thước và vị trí trong mục lục zip đều tính lại được từ nội dung nên không lưu; riêng việc này bớt thêm 6% ở pptx, 5% ở một jar và 2% ở docx.

**Một cái bẫy đáng nhớ.** Khối Huffman cố định không có phần đầu nào để kiểm, nên gần như byte nào cũng "đọc được" thành deflate. Bản đầu nhận nhầm một đoạn video thô là luồng zlib và làm `-x` lớn hơn 11%. Giờ luồng zlib đứng riêng phải khớp Adler-32 mới được nhận.

## 3. Fuzz theo độ phủ

`make fuzz` dựng bốn bộ libFuzzer với ASan và UBSan: bộ giải từng block, bộ đọc archive, khứ hồi mọi codec, và lớp đóng gói JPEG/zip.

### Bốn lỗi có từ trước

1. **Video khung lớn nén được nhưng không giải được.** Bộ ghi tạo block hơn 64 MB cho video cỡ 4K, còn bộ đọc từ chối mọi block trên 64 MB. Lệnh nén báo thành công, lúc giải mới hiện `corrupt header`. **Archive cũ không mất**: bản mới giải được. Khung rộng hoặc cao hơn 65.535 điểm ảnh, vốn không ghi nổi vào định dạng, giờ bị từ chối ngay lúc nén.
2. **Mô hình video của `-x` đọc quá cuối mảng trọng số.** Xảy ra cả với video thật. Vùng đọc nhầm vẫn nằm trong cùng cấu trúc nên hai chiều tính giống nhau, không sai dữ liệu, nhưng là hành vi không xác định trong C. Đã sửa mà archive không đổi byte nào.
3. **Bộ giải video của `-x` cộng tràn số nguyên với archive hỏng.** Đợt fuzz dài tìm ra. Archive vẫn bị từ chối đúng, nhưng phép cộng tràn là hành vi không xác định. Phép tính giờ chạy trên 64 bit.
4. **Bộ nén `vid` dịch trái số âm** khi vector chuyển động đổi dấu. Kết quả đúng trên mọi compiler đã thử, nhưng C không bảo đảm. Fuzz bỏ sót lỗi này vì mồi của nó không có cảnh chuyển động; mồi đã được bổ sung.

Mỗi lỗi có test hồi quy, và mỗi test đã được xác nhận là **thất bại trên bản chưa sửa**: clip 4K 3840×2160 (9 khung, 112 MB) phải giải khớp, hai clip nhỏ kích lỗi 2 và 4 phải cho đúng hash archive của bản cũ, và archive fuzz tìm ra được giữ trong `tests/fuzz/found/`. `make test-san` chạy lại toàn bộ test trên bản có ASan và UBSan, cũng nằm trong CI.

Trong mã mới, fuzz và bộ thử tự sinh bắt được ba lỗi trước khi phát hành: dịch trái số âm, cộng vào con trỏ rỗng, và JPEG hỏng có đoạn toàn số 0 bị coi là dựng lại đúng.

### Đã chạy bao nhiêu

| Bộ | Lượt | Lỗi còn lại |
|---|---:|---:|
| Bộ giải block (các codec cũ) | 53.140 | 0 |
| Bộ đọc archive | 75.139 | 0 |
| Lớp đóng gói JPEG/zip, định dạng cuối | 54.719 | 0 |
| Block v3 bị phá ngẫu nhiên (`make test-fuzz`) | 480 | 0 |

Đợt dài sau đó, hai vòng nối tiếp trên cùng kho mồi, khoảng 45 phút cho mỗi bộ:

| Bộ | Vòng 1 | Vòng 2, sau khi sửa |
|---|---:|---:|
| Bộ giải block | 12.299 | 12.485 |
| Bộ đọc archive | 16.881, dừng ở lỗi số 3 | 27.143 |
| Khứ hồi | 3.154 | 4.784 |
| Lớp đóng gói JPEG/zip | 15.784 | 13.364 |

Vòng 2 không tìm thêm lỗi nào.

Bộ mô hình chậm nên số lượt thấp so với fuzz thông thường. Độ phủ gần như đứng yên chứ chưa đứng hẳn.

**Còn lại:** file độc không làm hỏng bộ nhớ theo mọi phép thử ở đây, nhưng vẫn bắt được máy chạy lâu và tốn RAM, vì mô hình chậm. Chưa có ai bên ngoài kiểm độc lập.

## 4. Kiểm chứng

- Archive v2 và v3 cũ: nén lại 47 file đã công bố, so hash từng archive: 94/94 trùng.
- gcc -O2 và clang -O3 cho archive trùng hash trên 80 file mới (160 archive). Thêm 70 file nhỏ trùng cả ở gcc -O0.
- `make test`: 100 phép thử (27 + 63 + 10). Phần mới gồm 51 file JPEG/zip/PNG tự sinh, lành và hỏng, qua bốn cách nén, và 240 archive bị phá.
- Bộ sinh JPEG viết riêng, chỉ dùng Python chuẩn, làm được những thứ libjpeg không bao giờ làm: cắt chuỗi khối rỗng ở chỗ lạ, bit đệm 0, lấy mẫu 3×1.

## 5. Chưa làm được

- Archive docx 7,5 MB trong [báo cáo tháng 8](benchmark-260814-2331-pied-piper-deflate-transcode-negative-result-report.md) chưa đo lại.
- docx mới có một file mẫu trong corpus và một file thật đo riêng, đều nhỏ. Cần thêm file thật, nhất là file công khai để ai cũng kiểm lại được.
- File lớn: `pip` (`.whl` 1,95 MB) còn 927.448 byte nhưng mất 66 giây để nén, nên `pp` chỉ tự chọn `jpg`/`zip` tới 8 MB. Trên 64 MB, ảnh và luồng nén vắt qua ranh giới block thì để nguyên.
- Ảnh trong PDF kiểu DCT được tháo, nhưng chưa đo trên PDF thật. JPEG số học và JPEG 12-bit đi qua đường thường.
- PNG chưa có mô hình riêng cho điểm ảnh, chỉ biết độ dài hàng.
