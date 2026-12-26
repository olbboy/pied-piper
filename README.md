# pied-piper

Bộ nén **không mất dữ liệu** cho JPEG, MP3, zip/docx/PNG, bảng CSV, video thô, chuỗi thời gian và byte tổng quát. Viết bằng C99 thuần, khoảng 17.000 dòng, không cần thư viện ngoài.

Mã nguồn công khai, **miễn phí cho mục đích phi thương mại**. Dùng trong kinh doanh cần [giấy phép thương mại](COMMERCIAL.md).

## Bài toán

Bộ nén tổng quát như gzip hay zstd chỉ nhìn thấy byte. Chúng bỏ qua cấu trúc mà ta biết trước: số đo cảm biến thay đổi chậm, khung hình sau giống khung hình trước, còn bên trong MP3 và JPEG là hệ số tần số được ghi bằng bảng mã của thập niên 1990.

Bộ nén chuyên biệt khai thác được cấu trúc đó, nhưng thường chỉ làm một loại dữ liệu, và số đo của chúng khó kiểm lại. pied-piper gom nhiều codec chuyên biệt vào một công cụ, kèm cách để bất kỳ ai cũng kiểm được từng con số.

## Mục tiêu và hiện trạng

| Mục tiêu | Hiện trạng |
|---|---|
| Khôi phục đúng từng byte | 125 test đạt. 1.296 archive bị cố ý phá: không cái nào cho output sai |
| File nhỏ hơn công cụ tốt nhất cho từng loại | Đạt trên tổng của cả 10 nhóm đã đo, bằng chế độ tốt nhất |
| Nhanh khi cần nhanh | Codec `ts`, file một cột, một luồng: nén 69 MB/s (111 nếu bỏ tự kiểm), giải 160 MB/s; 4 luồng: 195 và 435 MB/s. Bảng cảm biến thật, một luồng, bỏ tự kiểm: nén 44–47, giải 111–121 MB/s; file vài chục KB nén chậm hơn nhiều, 3–10 MB/s |
| RAM không tăng theo cỡ file | Codec `ts`, 4 luồng: file 2 GB nén hết 14 MB, file 128 MB hết 13 MB. Bảng 39 cột, 1 GB: 130 MB |
| Ai cũng kiểm lại được | 127 file có SHA-256; gcc và clang cho archive trùng hash |

Dung lượng tiết kiệm được, càng cao càng tốt:

| Dữ liệu | `pp` thường | `pp` tốt nhất | Đối thủ mạnh nhất đã đo |
|---|---:|---:|---:|
| JPEG từ Scratch, 54 ảnh | 2,87% | **22,19%** | 18,30% (Lepton) |
| JPEG từ endless-sky, 18 ảnh | 0,99% | **20,68%** | 15,24% (Lepton) |
| docx, xlsx, pptx **thật**, 84 file | – | **59,06%** | 48,10% (preflate + Lepton + `zpaq -m5`) |
| MP3 độc lập, 15 file | 0,68% | **18,05%** | 15,21% (dx-audio V2) |
| MP3 của dx-audio, 10 file | 10,29% | **28,24%** | 26,78% (dx-audio V2) |
| Byte tổng quát, 6 file | 73,03% | **81,80%** | 80,98% (`zpaq -m5`) |
| Video quay thật, 2 clip | 85,49% | **90,87%** | 89,64% (x264 veryslow, lossless) |
| Telemetry **tổng hợp**, 8 file | 90,35% | **90,64%** | 86,51% (`xz -9e`) |
| CSV cảm biến **thật**, 6 file | 86,60% | **95,43%** | 93,90% (OpenZL có huấn luyện) |
| Cảm biến **thật**, 12 bảng, để cả bảng trong một file | 93,33% | **94,05%** | 90,93% (Pcodec mức 12) ¹ |

¹ OpenZL **có huấn luyện trước** chỉ chạy xong 10 trong 12 bảng. Trên 10 bảng đó nó đạt 92,45%, `-x` 94,39%, `pp` thường 93,42%.

"Tốt nhất" là `-x`, hoặc codec riêng với MP3, JPEG và zip; ba loại này được nhận ra tự động. Số từng file ở báo cáo [file văn phòng](plans/reports/benchmark-261226-1100-pied-piper-office-report.md), báo cáo [ảnh chụp màn hình trong file văn phòng](plans/reports/benchmark-261226-1400-pied-piper-jumps-report.md), báo cáo [JPEG và zip](plans/reports/benchmark-261225-1600-pied-piper-jpeg-zip-fuzz-report.md) và báo cáo [các nhóm còn lại](plans/reports/benchmark-261225-1130-pied-piper-context-mixing-mp3-verify-report.md), báo cáo [cảm biến thật](plans/reports/benchmark-261225-2000-pied-piper-real-sensor-data-report.md), báo cáo [`ts` mới](plans/reports/benchmark-261226-0400-pied-piper-ts-grid-report.md), báo cáo [bảng nhiều cột](plans/reports/benchmark-261226-0600-pied-piper-ts-table-report.md) và báo cáo [CSV](plans/reports/benchmark-261225-2100-pied-piper-csv-codec-report.md).

## Giới hạn

- **Chế độ tốt nhất rất chậm.** 0,13–0,9 MB/s mỗi luồng, giải nén chậm gần như nén (bảng cảm biến giải nhanh hơn nén: 398 MB, 4 luồng, nén 0,81 và giải 7,1 MB/s, [báo cáo](plans/reports/benchmark-261227-0030-pied-piper-ts-x-restore-report.md)), khoảng 80–180 MB RAM cho một luồng ở các file đã đo. Riêng `jpg` và `zip` giữ cả file trong bộ nhớ, tới 64 MB mỗi khối, nên file lớn tốn hơn nhiều. Với zip, tốc độ tính theo dữ liệu **đã bung**: docx 38 KB bung ra 917 KB mất 5 giây. Hợp với lưu trữ lâu dài, không hợp với dữ liệu nóng.
- **JPEG nhỏ hơn Lepton nhưng chậm hơn khoảng 38 lần:** 0,21 so với 8 MB/s, một luồng, cả hai chiều. Ảnh cỡ 70 KB mất khoảng 0,35 giây.
- **Với dữ liệu cảm biến thật, `pp` nhỏ hơn Pcodec nhưng chậm hơn.** So với Pcodec mức 8: nhỏ hơn 29,7% trên 12 bảng, nhưng chỉ 5,1% trên 9 bảng giữ riêng để kiểm; giải chậm hơn khoảng 15 lần, và còn thua ở 2 trên 21 bảng đó (0,6% và 10,7%).
- **Bảng nhiều cột hãy để chung một file `.f64`, đừng tách ra.** `pp` tự tách cột và đoán cột này từ cột kia, nên nhỏ hơn nén từng cột. Lợi tuỳ dữ liệu: 14,8% trên 12 bảng nhà máy, chỉ 1,0% trên 9 bảng giữ riêng để kiểm ([báo cáo](plans/reports/benchmark-261226-1500-pied-piper-ts-join-report.md)). Đổi lại, nén 12 bảng nhà máy chậm hơn 37% so với khi không đoán chéo; hai tập còn lại không chậm hơn ([báo cáo tốc độ](plans/reports/benchmark-261227-0245-pied-piper-ts-speed-2-report.md)).
- **Nếu dữ liệu đang là CSV và cần nhỏ nhất, cứ để nguyên CSV rồi dùng `-x`.** Trên 5 file đo được cả hai dạng, tổng nhỏ hơn 12% so với cách tốt nhất nén các con số, dù ở 2 file thì lớn hơn 1–2%. CSV không có `-x` thì `pp` vẫn thua `xz` và `zstd -19`.
- **Không thắng ở mọi file.** dx-audio V2 hơn 2,5% ở một bài nhạc, `zpaq` hơn ở một file lớn, x264 hơn sát nút ở một clip. paq8px và cmix chưa được so và nhiều khả năng còn nhỏ hơn.
- **File Office: nhỏ lợi nhiều, lớn lợi ít.** File dưới 50 KB giảm 71,7%, file trên 200 KB giảm 56,9%. Bản `pp` cũ không giải được archive Office tạo từ 26/12/2026.
- **MP4 không nhỏ đi.** pp chưa có codec cho H.264. JPEG và zip lớn hơn 8 MB mặc định đi đường nhanh, vì chế độ này mất hơn nửa phút cho mỗi MB zip; muốn nhỏ thì thêm `-k jpg` hoặc `-k zip`.
- **Video thường thua ở vài loại cảnh.** Không có `-x` thì x264 lossless vẫn nhỏ hơn ở cảnh tĩnh và ảnh chụp chi tiết.
- **Trùng lặp tầm xa bị bỏ lỡ** vì mỗi block được nén độc lập. Đây là đánh đổi có chủ ý.
- **File `.pp` lạ vẫn cần cẩn thận.** Mọi bộ giải đã qua fuzz theo độ phủ và không còn lỗi bộ nhớ nào được biết, nhưng chưa ai bên ngoài kiểm độc lập. File độc vẫn có thể bắt máy chạy rất lâu, nên hãy đặt giới hạn thời gian và RAM.
- **`-x`, `mp3`, `jpg` và `zip` mới chỉ thử trên Linux x86-64.** Chưa kiểm trên ARM hay macOS.

> **Archive `ts` tạo từ ngày 26/12/2026 cần `pp` mới để giải.** Bản cũ báo block hỏng. Chiều ngược lại vẫn đọc được.

> Nếu có archive `ts` tạo bằng bản cũ hơn bản này, hãy kiểm bằng `pp t` khi còn giữ file gốc. Hai lỗi đã sửa ngày 25/12/2026 từng khiến archive không giải được: cột timestamp micro giây bị ngắt từ 6 giờ trở lên, và cột số thập phân có giá trị −0,0 (tìm ra trên dữ liệu cảm biến thật).

## Dùng nhanh

```bash
make
```

```bash
./pp c data.f64 out.pp     # nén, tự chọn codec
./pp c -x data.bin out.pp  # nhỏ nhất, chậm
./pp c -x log.csv out.pp   # bảng CSV, mã hoá theo từng cột
./pp c song.mp3 out.pp     # MP3, khôi phục đúng từng byte
./pp c photo.jpg out.pp    # JPEG, cũng vậy
./pp c report.docx out.pp  # zip, docx, xlsx, jar, gzip, PNG
./pp d out.pp data.f64     # giải nén
./pp t out.pp              # kiểm archive, không ghi gì
./pp v out.pp data.f64     # so archive với bản gốc
```

Y4M, MP3, JPEG, zip, gzip và PNG được nhận ra theo nội dung, `.f64` theo tên, còn lại dùng codec tổng quát. Video thô không có header cần kích thước:

```bash
./pp c -g 1920x1080 raw.yuv out.pp
```

`ts`, `-x`, `mp3`, `jpg` và `zip` đọc lại archive từ đĩa rồi so với bản gốc trước khi báo thành công.

| Lệnh | Việc |
|---|---|
| `make test` | 125 test khôi phục, có cả archive bị phá |
| `make test-san` | chạy lại cả 125 test trên bản dừng ngay ở mọi truy cập sai hay phép tính không xác định |
| `make test-fuzz` | phá bộ giải dưới ASan và UBSan |
| `make fuzz` | fuzz theo độ phủ bằng libFuzzer, cần clang |
| `make test-heavy` | file 4 GB với trần RAM 500 MB |
| `make demo` | so với gzip, zstd, lz4 |
| `make bench-max-check` | tải corpus, nén lại, so hash với bản đã công bố |

## Kiến trúc

```
file ─► cắt block ─► mỗi block nén độc lập, song song ─► container có bảng chỉ mục + CRC-32
```

Không block nào cần block bên cạnh. Nhờ vậy nén và giải chia được cho mọi nhân, giải được một block bất kỳ, và RAM chỉ phụ thuộc số luồng nhân cỡ block.

| Codec | Dữ liệu | Ý tưởng chính |
|---|---|---|
| `ts` | float64 theo thời gian | tìm số đếm gốc của cảm biến và bước nhân của nó, tự dò số cột rồi mã hoá riêng từng cột |
| `lz` | byte bất kỳ | tìm chuỗi lặp, chọn đường rẻ nhất theo giá bit thật |
| `vid` | video thô | đoán điểm ảnh từ lân cận, khung trước, hoặc bù chuyển động |
| `mp3` | MP3 | tháo lớp Huffman, đoán hệ số bằng cách kéo dài tín hiệu âm thanh và tìm đoạn nhạc giống |
| `jpg` | JPEG | tháo lớp Huffman, đoán hệ số từ khối lân cận, biên khối và các kênh khác |
| `csv` | bảng CSV, chỉ với `-x` | giữ nguyên chữ, xếp theo cột, đoán ô kế tiếp từ hàng trên, cột liên quan và đồng hồ |
| `zip` | zip, docx, xlsx, pptx, jar, gzip, PNG | mở ra nén phần ruột, đoán lại các lựa chọn của bộ nén gốc và chỉ ghi chỗ sai; biết sẵn khuôn mẫu của file Office |

`-x` thay phần mã hoá của ba codec đầu bằng **trộn context**: khoảng 20 dự đoán cho mỗi bit, một mạng nhỏ học trọng số ngay trong lúc chạy. Tất cả dùng số nguyên, nên archive không đổi theo compiler hay máy đã thử.

Chi tiết: [chế độ thường](docs/pied-piper-compressor.md), [chế độ tỷ lệ cao và MP3](docs/max-mode.md).

## Bài toán đang mở

1. **Tốc độ** của chế độ tỷ lệ cao.
2. **Kiểm chứng trên ARM và macOS.**
3. **PNG**: mô hình riêng cho điểm ảnh.
4. **Dữ liệu thật** cho mọi loại, từ nhiều nguồn hơn.

Mốc cần vượt cho từng mục ở [ROADMAP.md](ROADMAP.md).

## Cách đóng góp

Có ích nhất là một file làm `pp` hỏng, hoặc một phép đo cho thấy số ở đây sai. Hai việc này không cần thủ tục gì. Đóng góp mã cần đồng ý với [CLA](CLA.md), vì dự án có bán giấy phép thương mại. Cách làm ở [CONTRIBUTING.md](CONTRIBUTING.md).

Kết quả âm cũng được giữ lại kèm số đo trong `docs/` và `plans/reports/`, để lần thử sau bắt đầu từ phép đo chứ không từ đầu. Các báo cáo tháng 8 ghi đường dẫn `tools/pied-piper/` vì dự án khi ấy nằm trong một repo khác.

## Giấy phép

[PolyForm Noncommercial 1.0.0](LICENSE). Được dùng, sửa và chia sẻ cho mục đích phi thương mại. Đây không phải giấy phép mã nguồn mở theo định nghĩa của OSI, vì có giới hạn mục đích sử dụng.

- **Dùng cho kinh doanh:** xem [COMMERCIAL.md](COMMERCIAL.md), liên hệ minhdatplus@gmail.com.
- **Phiên bản cũ:** tới và gồm commit `2869ba1` vẫn theo [MIT](LICENSES/MIT.txt).
- **Mã bên thứ ba:** xem [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).

Required Notice: Copyright (c) 2026 Alex (minhdatplus@gmail.com)
