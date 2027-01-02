# drea

**drea** là bộ nén không mất dữ liệu, hiểu được thứ nó đang nén. Nó tháo JPEG, MP3, PNG, GIF, file Office, bảng CSV, video thô và số đo cảm biến ra theo đúng cấu trúc của từng loại, rồi khi giải nén dựng lại đúng từng byte.

Viết bằng C99 thuần, khoảng 20.000 dòng, không cần thư viện ngoài. Mã nguồn công khai, **miễn phí cho mục đích phi thương mại**; dùng trong kinh doanh cần [giấy phép thương mại](COMMERCIAL.md).

## Nguồn cảm hứng: pied-piper

drea được truyền cảm hứng từ **pied-piper**, theo hai nghĩa.

**Pied Piper trong phim.** Đây là công ty khởi nghiệp hư cấu của loạt phim *Silicon Valley* (HBO), nổi tiếng với thuật toán nén "middle-out". Thuật toán ấy không có thật, và không bộ nén nào làm nhỏ được mọi loại dữ liệu. Nhưng nó gợi ra một câu hỏi thật: nếu làm nghiêm túc, đo đạc đàng hoàng, thì đi được tới đâu? Phần nào là hư cấu, phần nào là khoa học đã được tách riêng trong [báo cáo nghiên cứu](plans/reports/research-260813-0223-pied-piper-algorithm-fact-vs-fiction-report.md) mở đầu dự án.

**Dự án pied-piper.** Câu trả lời đầu tiên là một dự án mang chính tên đó, với lệnh `pp`. drea kế thừa trực tiếp mã nguồn, định dạng file, bộ test và toàn bộ số đo của nó, rồi đi tiếp dưới tên mới.

Trong drea, "middle-out" có một nghĩa cụ thể: mỗi khối dữ liệu được nén độc lập, nên có thể bắt đầu nén hoặc giải từ giữa file, từ hai đầu, hay ở mọi chỗ cùng lúc.

## Vì sao cần drea

Bộ nén tổng quát như gzip hay zstd chỉ nhìn thấy byte. Chúng bỏ qua những điều ta biết trước: số đo cảm biến thay đổi chậm, khung hình sau giống khung hình trước, còn bên trong MP3 và JPEG là hệ số tần số được ghi bằng bảng mã của thập niên 1990.

Bộ nén chuyên biệt khai thác được cấu trúc đó, nhưng thường chỉ làm một loại dữ liệu, và số đo của chúng khó kiểm lại. drea gom nhiều codec (bộ mã hoá cho một loại dữ liệu) vào một công cụ, kèm cách để ai cũng kiểm được từng con số.

## Kết quả

Dung lượng tiết kiệm được, càng cao càng tốt:

| Dữ liệu | `drea` thường | `drea` tốt nhất | Đối thủ mạnh nhất đã đo |
|---|---:|---:|---:|
| JPEG từ Scratch, 54 ảnh | 2,87% | 23,79% | **25,06%** (`paq8px -8`) |
| JPEG từ endless-sky, 18 ảnh | 0,99% | **22,00%** | 18,18% (`paq8px -8`, có packJPG giúp) |
| docx, xlsx, pptx **thật**, 84 file | – | **63,79%** | 58,99% (precomp + `paq8px -8T`) |
| PNG **thật**, 87 ảnh | – | **49,90%** | 42,36% (`paq8px -8`, có hoặc không có precomp) |
| PNG ảnh chụp 4–12,5 megapixel, 14 ảnh | – | **43,14%** | 32,31% (JPEG XL, chỉ giữ điểm ảnh) |
| MP3 độc lập, 15 file | 0,68% | **18,05%** | 15,21% (dx-audio V2) |
| MP3 của dx-audio, 10 file | 10,29% | **28,24%** | 26,78% (dx-audio V2) |
| Byte tổng quát, 6 file | 73,03% | **81,80%** | 80,98% (`zpaq -m5`) |
| Video quay thật, 2 clip | 85,49% | **90,87%** | 89,64% (x264 veryslow, lossless) |
| Telemetry **tổng hợp**, 8 file | 90,35% | **90,71%** | 86,51% (`xz -9e`) |
| CSV cảm biến **thật**, 6 file | 86,60% | **95,43%** | 93,90% (OpenZL có huấn luyện) |
| Cảm biến **thật**, 12 bảng, để cả bảng trong một file | 93,33% | **94,05%** | 90,93% (Pcodec mức 12) ¹ |
| Trọng số mô hình bfloat16, 6 mô hình, 21,3 GB | 34,39% | **34,45%** | 33,46% (ZipNN 0.5.4) ² |

"Tốt nhất" là tuỳ chọn `-x`, hoặc codec riêng với MP3, JPEG và zip; ba loại này được nhận ra tự động. Đây là số trên tổng của cả nhóm: drea không thắng ở từng file, và thua paq8px ở nhóm JPEG đầu tiên, xem [Giới hạn](#giới-hạn).

¹ OpenZL **có huấn luyện trước** chỉ chạy xong 10 trong 12 bảng. Trên 10 bảng đó nó đạt 92,45%, `drea -x` 94,39%, `drea` thường 93,42%.

² Sáu mô hình thuộc năm họ, từ 0,5 đến 7,7 GB. Bản thường nhỏ hơn ZipNN 1,1–1,7% ở cả sáu, 1,40% trên tổng. Từ file đến file, nó nén cả sáu trong 8,2 giây và giải trong 8,5 giây, ZipNN 12,6 và 9,1 giây. Các số này dao động nhiều vì phần lớn là ghi đĩa: ngày 29/12/2026, lúc máy rảnh hơn, ZipNN chỉ mất 8,9 và 4,9 giây. `-x` nhỏ hơn ZipNN 1,2–1,8% và mất khoảng 30 giây mỗi chiều ([báo cáo](plans/reports/benchmark-270101-0025-drea-bf16-six-models-row-column-zipnn-report.md)). Chưa đo DFloat11. Mức giảm khoảng một phần ba là gần trần của mọi cách không mất dữ liệu, vì khoảng nửa số bit của một trọng số là nhiễu ([báo cáo trên một mô hình](plans/reports/benchmark-261229-0251-drea-bf16-weights-codec-report.md)).

Ngoài dung lượng:

| Điều được hứa | Hiện trạng |
|---|---|
| Khôi phục đúng từng byte | 176 test đạt. Trong 3.320 archive bị cố ý phá, không cái nào cho ra dữ liệu sai |
| Nhanh khi cần nhanh | Codec `ts`, file một cột, một luồng: nén 69 MB/s (111 nếu bỏ tự kiểm), giải 160 MB/s. Bốn luồng: 195 và 435 MB/s. Bảng cảm biến thật, một luồng, bỏ tự kiểm: nén 61–69, giải 134–160 MB/s (đo sau, lúc máy ảo nhanh hơn khoảng 20%). File vài chục KB nén chậm hơn nhiều |
| RAM không tăng theo cỡ file | Codec `ts`, 4 luồng: file 128 MB nén hết 13 MB, file 2 GB hết 14 MB. Bảng 39 cột, 1 GB: 139 MB |
| Archive giống nhau trên mọi hệ đã thử | Linux x86-64, ARM, macOS và Windows trùng từng byte trên 190 file mẫu |

Số từng file nằm trong các báo cáo: [file Office](plans/reports/benchmark-261226-1100-pied-piper-office-report.md), [ảnh chụp màn hình bên trong](plans/reports/benchmark-261226-1400-pied-piper-jumps-report.md) và [bảng tính, GIF](plans/reports/benchmark-261230-1945-drea-excel-gif-report.md) · [PNG](plans/reports/benchmark-261227-2300-pied-piper-png-report.md) và [ảnh chụp cỡ lớn](plans/reports/benchmark-261228-2100-pied-piper-png-photo-speed-report.md) · [JPEG, zip](plans/reports/benchmark-261225-1600-pied-piper-jpeg-zip-fuzz-report.md) và [JPEG so với paq8px](plans/reports/benchmark-270101-2205-drea-jpeg-paq8px-report.md), [dữ liệu kèm theo ảnh](plans/reports/benchmark-270101-2357-drea-jpeg-metadata-report.md) · [MP3, video, byte tổng quát](plans/reports/benchmark-261225-1130-pied-piper-context-mixing-mp3-verify-report.md) · [cảm biến](plans/reports/benchmark-261225-2000-pied-piper-real-sensor-data-report.md), [codec `ts`](plans/reports/benchmark-261226-0400-pied-piper-ts-grid-report.md), [bảng nhiều cột](plans/reports/benchmark-261226-0600-pied-piper-ts-table-report.md) · [CSV](plans/reports/benchmark-261225-2100-pied-piper-csv-codec-report.md) · [trọng số mô hình](plans/reports/benchmark-261229-0251-drea-bf16-weights-codec-report.md).

## Dùng nhanh

```bash
make
```

```bash
./drea c report.docx out.drea    # nén, tự chọn codec theo nội dung
./drea d out.drea report.docx    # giải nén
./drea t out.drea                # kiểm archive, không ghi gì
./drea v out.drea report.docx    # so archive với bản gốc
```

Chọn cách nén theo dữ liệu:

```bash
./drea c data.f64 out.drea       # số đo float64, nhận ra theo đuôi .f64
./drea c song.mp3 out.drea       # MP3, JPEG, PNG, GIF, zip, gzip, Y4M nhận ra theo nội dung
./drea c model.safetensors out.drea       # trọng số bfloat16 của mô hình, nhận ra theo header
./drea c -x log.csv out.drea     # nhỏ nhất nhưng chậm; CSV được mã hoá theo từng cột
./drea c -g 1920x1080 raw.yuv out.drea    # video thô không có header thì cần kích thước
```

Lấy vài hàng ra khỏi một bảng số đo đã nén, chỉ đọc những khối chứa chúng:

```bash
./drea index -c 8 --time 0:s nam-2026.drea   # một lần: bảng 8 cột, cột đầu là giờ tính bằng giây
./drea cut --from 2026-07-20 --to 2026-07-21 nam-2026.drea ngay.f64    # không gồm mốc --to
./drea cut --rows 1728000:1736640 nam-2026.drea ngay.f64               # hoặc theo số hàng, đếm từ 0
```

`cut` kiểm lỗi riêng từng khối nó đọc. Nó chỉ nhận archive `ts`, và chưa lấy riêng vài cột được ([chi tiết](docs/max-mode.md#lấy-vài-hàng)).

Nén một mô hình đã tinh chỉnh (học tiếp từ một mô hình có sẵn) theo mô hình gốc của nó. Archive chỉ ghi chỗ khác nhau:

```bash
./drea c --base goc.safetensors tinh-chinh.safetensors out.drea
./drea d --base goc.safetensors out.drea tinh-chinh.safetensors    # t và v cũng cần --base
```

| Bản tinh chỉnh | Chưa nén | `drea` thường | Có `--base` |
|---|---:|---:|---:|
| Smol-Hub-tldr | 723,7 MB | 474,7 MB | **102,9 MB** (giảm 85,8%) |
| Qwen2.5-3B-Instruct, hai file | 6.171,9 MB | 4.050,3 MB | **1.709,9 MB** (giảm 72,3%) |
| YarnGPT2 | 731,5 MB | 470,8 MB | **278,2 MB** (giảm 62,0%) |
| SmolLM2-360M-Instruct | 723,7 MB | 475,2 MB | **319,5 MB** (giảm 55,8%) |

So với các cách khác cũng dùng mô hình gốc, trên ba bản tinh chỉnh của SmolLM2-360M (MB, càng nhỏ càng tốt):

| Cách nén | SmolLM2-360M-Instruct | Smol-Hub-tldr | YarnGPT2 |
|---|---:|---:|---:|
| `drea --base` | **319,5** | **102,9** | **278,2** |
| ZipNN 0.5.4 trên XOR ³ | 385,3 | 196,7 | 335,6 |
| `zstd -19` trên XOR | 383,7 | 181,5 | 335,9 |
| `xz -9` trên XOR | 384,7 | 175,6 | 337,5 |
| BitX của ZipLLM, dựng lại ⁴ | 406,2 | 253,6 | 399,7 |
| `zstd -3 --patch-from` | 565,6 | 564,7 | 562,6 |

XOR so từng bit của hai mô hình: bit giống nhau thành 0. Bảng này chỉ so cỡ file, trên một mô hình gốc; drea chậm hơn. Với 16 luồng, trong bộ nhớ, ZipNN nén nhanh hơn 4,2–5,2 lần và giải nhanh hơn 3,6–4,7 lần; BitX 1,8–2,2 và 1,7–2,3 lần ([cách đo](plans/270101-0104-bf16-base/spikes/spike-results.md)).

³ ZipNN chỉ nhận hai file cùng độ dài, nên ma trận được ghép sẵn rồi mới đưa cho nó.

⁴ Viết lại theo mã nguồn công khai, không phải chương trình của họ. BitX không ghép bảng từ khi số từ khác nhau; nếu cho nó ghép như drea thì hai cột cuối là 216,9 và 371,5.

**Phải giữ file gốc:** mất nó, hoặc nó đổi dù một byte ở phần được dùng, thì archive không giải được nữa. drea báo lỗi khi bản gốc thiếu, sai hay đã bị sửa, và không ghi đè lên nó. Cả hai file phải là safetensors chứa bfloat16; mỗi lần chạy nhận một file gốc ([chi tiết](docs/max-mode.md#nén-theo-mô-hình-gốc)).

`ts`, `-x`, `mp3`, `jpg`, `zip` và trọng số mô hình đọc lại archive từ đĩa rồi so với bản gốc trước khi báo thành công. Chạy `./drea` không tham số để xem mọi tuỳ chọn.

**Trên Windows:** cài [MSYS2](https://www.msys2.org), mở cửa sổ UCRT64 rồi chạy hai lệnh dưới. `drea.exe` tạo ra chạy được từ PowerShell, không cần MSYS2 nữa.

```bash
pacman -S make mingw-w64-ucrt-x86_64-gcc
```

```bash
make CC=gcc
```

## Cách hoạt động

```
file ─► cắt khối ─► mỗi khối nén độc lập, song song ─► archive có bảng chỉ mục + CRC-32
```

Không khối nào cần khối bên cạnh. Nhờ vậy nén và giải chia được cho mọi nhân, giải được một khối bất kỳ, và RAM chỉ phụ thuộc số luồng nhân cỡ khối.

| Codec | Dữ liệu | Ý tưởng chính |
|---|---|---|
| `ts` | float64 theo thời gian | tìm số đếm gốc của cảm biến và bước nhân của nó, tự dò số cột rồi mã hoá riêng từng cột |
| `lz` | byte bất kỳ | tìm chuỗi lặp, chọn đường rẻ nhất theo giá bit thật |
| `vid` | video thô | đoán điểm ảnh từ lân cận, khung trước, hoặc bù chuyển động |
| `mp3` | MP3 | tháo lớp Huffman, đoán hệ số bằng cách kéo dài tín hiệu âm thanh và tìm đoạn nhạc giống |
| `jpg` | JPEG | tháo lớp Huffman, đoán hệ số từ khối lân cận, biên khối và các kênh khác |
| `csv` | bảng CSV, chỉ với `-x` | giữ nguyên chữ, xếp theo cột, đoán ô kế tiếp từ hàng trên, cột liên quan và đồng hồ |
| `zip` | zip, docx, xlsx, pptx, jar, gzip, PNG, GIF | mở ra nén phần ruột, đoán lại các lựa chọn của bộ nén gốc và chỉ ghi chỗ sai; biết sẵn khuôn mẫu của file Office và đọc bảng tính theo cột; PNG và GIF có mô hình điểm ảnh riêng |
| `bf16` | trọng số bfloat16 trong file safetensors | đoán số mũ từ độ lớn trung bình của hàng và của cột, rồi mã hoá phần lệch bằng một lần tra bảng; với `-x` thì thử thêm một mô hình tự học; dấu và các bit thấp là nhiễu nên chép nguyên; với `--base` thì chỉ ghi mỗi trọng số lệch bao nhiêu bước so với mô hình gốc |

`-x` thay phần mã hoá của ba codec đầu bằng **trộn context**: khoảng 20 dự đoán cho mỗi bit, một mạng nhỏ học trọng số ngay trong lúc chạy. Tất cả dùng số nguyên, nên archive không đổi theo trình dịch hay máy đã thử.

Chi tiết: [chế độ thường](docs/drea-compressor.md), [chế độ tỷ lệ cao, MP3 và trọng số mô hình](docs/max-mode.md).

## Giới hạn

**Tốc độ và bộ nhớ**

- **Chế độ tốt nhất rất chậm:** 0,13–0,9 MB/s mỗi luồng, giải chậm gần như nén, khoảng 80–180 MB RAM một luồng ở các file đã đo. Hợp với lưu trữ lâu dài, không hợp với dữ liệu nóng. Riêng bảng cảm biến giải nhanh hơn nén: 398 MB, 4 luồng, nén 0,81 và giải 7,1 MB/s ([báo cáo](plans/reports/benchmark-261227-0030-pied-piper-ts-x-restore-report.md)).
- **`jpg` và `zip` giữ cả file trong bộ nhớ,** tới 64 MB mỗi khối. Tốc độ của zip tính theo dữ liệu **đã bung**: docx 38 KB bung ra 917 KB mất 5 giây.
- **PNG khoảng 0,5 MB/s mỗi chiều,** tính theo điểm ảnh đã bung. Một ảnh 12 megapixel mất 60–85 giây và khoảng 0,3 GB RAM, còn JPEG XL giải trong dưới 10 giây. Ảnh có nhiều vùng lặp hay rất mịn (5 trong 15 ảnh đã đo) chậm gấp đôi ([báo cáo](plans/reports/benchmark-261228-2100-pied-piper-png-photo-speed-report.md)).
- **JPEG rất chậm:** khoảng 0,16 MB/s, một luồng, cả hai chiều, trên máy ảo Intel Xeon 2,1 GHz ([báo cáo](plans/reports/benchmark-270102-1645-drea-jpeg-speed-report.md)), còn Lepton khoảng 8 MB/s. Ảnh 70 KB mất khoảng 0,4 giây. Lepton giảm ít hơn: 18,30% ở nhóm Scratch và 15,24% ở nhóm endless-sky.
- **JPEG thường lớn hơn paq8px:** 1,7% ở 54 ảnh Scratch, thua 51 ảnh, và 4,2% ở 129 ảnh lấy từ file Office ([báo cáo](plans/reports/benchmark-270102-0655-drea-jpeg-pixels-report.md)). Ảnh kiểu tải dần (progressive) thì `drea` nhỏ hơn ở cả 11 ảnh. Hồ sơ màu dùng để in, nằm trong một số ảnh, thì `drea` nén nhỏ hơn paq8px 21% ([báo cáo](plans/reports/benchmark-270101-2357-drea-jpeg-metadata-report.md)). Đổi lại, paq8px tốn khoảng 28 lần thời gian CPU của mô hình JPEG trước; chưa đo lại với mô hình mới, vốn chậm hơn 2,1 lần ([báo cáo](plans/reports/benchmark-270101-2205-drea-jpeg-paq8px-report.md)).
- **File lớn hơn 8 MB:** JPEG, PNG và zip mặc định đi đường nhanh. Với ảnh chụp PNG, đường này gần như không giảm được gì. Muốn nhỏ nhất thì thêm `-k jpg` hoặc `-k zip`.

**Tỷ lệ nén**

- **Không thắng ở mọi file.** dx-audio V2 hơn 2,5% ở một bài nhạc, `zpaq` hơn ở một file lớn, x264 hơn sát nút ở một clip. paq8px (có precomp mở file giúp) nhỏ hơn ở 19 trong 84 file Office, dù tổng lớn hơn ([báo cáo](plans/reports/benchmark-261230-1945-drea-excel-gif-report.md)), và ở 24 trong 87 ảnh PNG ([báo cáo](plans/reports/benchmark-261230-1156-drea-vs-paq8px-precomp-report.md)). Chưa so với cmix.
- **MP4 không nhỏ đi,** vì chưa có codec cho H.264. Với video thô, không có `-x` thì x264 lossless vẫn nhỏ hơn ở cảnh tĩnh và ảnh chụp chi tiết.
- **Cảm biến thật:** so với Pcodec mức 8, drea nhỏ hơn 29,7% trên 12 bảng nhưng chỉ 5,1% trên 9 bảng giữ riêng để kiểm, còn thua ở 2 trên 21 bảng đó, và giải chậm hơn khoảng 15 lần.
- **Bảng nhiều cột nên để chung một file `.f64`.** drea đoán cột này từ cột kia nên nhỏ hơn nén từng cột: 14,8% trên 12 bảng nhà máy, chỉ 1,0% trên 9 bảng giữ riêng ([báo cáo](plans/reports/benchmark-261226-1500-pied-piper-ts-join-report.md)). Đổi lại, nén 12 bảng nhà máy chậm hơn khoảng một phần ba ([báo cáo tốc độ](plans/reports/benchmark-261227-0400-pied-piper-ts-speed-3-report.md)); bảng có nhiều cột cùng loại nằm cạnh nhau cũng nén và giải chậm hơn. Vài bảng vẫn bị nhận sót cột, mất 1–3% ([báo cáo](plans/reports/benchmark-261227-0610-pied-piper-ts-columns-report.md)).
- **Dữ liệu đang là CSV thì cứ để nguyên và dùng `-x`,** nếu cần nhỏ nhất. Trên 5 file đo được cả hai dạng, tổng nhỏ hơn 12% so với cách tốt nhất nén các con số, dù ở 2 file thì lớn hơn 1–2%. CSV không có `-x` thì drea vẫn thua `xz` và `zstd -19`.
- **File Office: nhỏ lợi nhiều, lớn lợi ít.** File dưới 50 KB giảm 73,1%, trên 200 KB giảm 62,3%.
- **PNG kèm nhiều dữ liệu ngoài điểm ảnh lợi ít.** drea giữ lại từng byte của file, còn WebP và JPEG XL bỏ phần đó. Trên 87 ảnh, drea lớn hơn WebP ở 14 file, phần lớn vì lý do này.
- **Trọng số mô hình: mới có bfloat16 trong safetensors.** Khi giải, phần tính toán của ZipNN nhanh hơn, nên đĩa càng nhanh ZipNN càng có lợi; trên đĩa của máy đã đo, thời gian ghi file che gần hết chênh lệch đó. `-x` chỉ nhỏ thêm khoảng 0,1% mà chậm hơn nhiều lần. Trọng số ngẫu nhiên nhưng lặp lại y hệt ở gần nhau thì bản thường không thấy; `-x` thấy khi hơn 1/4 khối lặp, ít hơn thì `-k lz` nhỏ hơn. Nén dùng 220–290 MB RAM, giải 130 MB, bất kể cỡ file. Kiểu float16, float32 và định dạng GGUF đi đường `lz` như trước; trên file bfloat16 đã đo, đường đó mất 93 giây thay vì 1 giây. Archive phải giải ra file rồi mới nạp được mô hình: drea không chạy mô hình từ dạng nén.
- **`--base` chỉ có lợi khi có đúng mô hình gốc,** và mới đo trên bốn bản tinh chỉnh thuộc hai họ. Mô hình đứng riêng, hay bản gốc không liên quan, thì không nhỏ hơn cách thường. Giải chậm hơn cách thường: trên máy x86-64, 4 luồng, trọng số tự tạo, 296–612 so với 1.009–1.286 MB/s. RAM cao nhất đã đo là 342 MB khi nén và 220 MB khi giải ([số đo](plans/270101-0104-bf16-base/spikes/spike-results.md)).
- **Trùng lặp ở rất xa nhau bị bỏ lỡ** vì mỗi khối được nén độc lập. Đây là đánh đổi có chủ ý.

**An toàn và nền tảng**

- **Archive lạ vẫn cần cẩn thận.** Mọi bộ giải đã qua fuzz (thử bằng dữ liệu phá ngẫu nhiên) và không còn lỗi bộ nhớ nào được biết, nhưng chưa ai bên ngoài kiểm độc lập. File độc vẫn có thể bắt máy chạy rất lâu, nên hãy đặt giới hạn thời gian và RAM.
- **Đã kiểm trên** Linux x86-64, ARM Linux và macOS ([báo cáo](plans/reports/test-261227-0940-pied-piper-arm-macos-report.md)), Windows x86-64 ([báo cáo](plans/reports/test-261227-1600-pied-piper-windows-report.md)). Máy big-endian (IBM Z) mới thử trên máy giả lập ([báo cáo](plans/reports/test-261227-1930-pied-piper-big-endian-report.md)). Chưa thử Windows trên ARM, máy 32 bit và trình dịch MSVC.

## Dành cho người từng dùng pied-piper

- **Archive `.pp` cũ vẫn giải được:** `./drea d cu.pp ban-goc`. drea nhận archive theo nội dung, không theo đuôi file.
- **Định dạng không đổi.** Bốn byte đầu của archive vẫn là `PPMO`, dấu vết của tên cũ, và archive trùng từng byte với bản `pp` ngay trước khi đổi tên.
- **Những thứ đã đổi:** lệnh `pp` thành `drea`, đuôi gợi ý `.pp` thành `.drea`, biến môi trường và cờ dịch `PP_...` thành `DREA_...`.
- **Những thứ giữ nguyên:** thư mục `plans/` là hồ sơ có ngày tháng, nên vẫn ghi tên pied-piper và lệnh `pp`. Các báo cáo tháng 8 còn ghi đường dẫn `tools/pied-piper/`, vì khi ấy dự án nằm trong một repo khác.

Nếu còn dùng một bản `pp` cũ ở nơi khác, nó có thể không đọc được archive mới. Bản cũ báo lỗi chứ không cho ra dữ liệu sai:

| Archive chứa | Tạo từ ngày này thì cần bản từ ngày đó trở đi |
|---|---|
| `ts`, file Office | 26/12/2026 |
| PNG; `ts` có cột gốc là float32 | 27/12/2026 |
| PNG ảnh chụp | 28/12/2026 |
| trọng số bfloat16 (safetensors) | 29/12/2026 |
| GIF; file Office có đọc bảng tính theo cột | 30/12/2026 |
| trọng số bfloat16 nén từ ngày 31/12/2026 | 31/12/2026 |
| mô hình nén với `--base` | 01/01/2027 |

> Archive `ts` tạo **trước ngày 25/12/2026** nên được kiểm bằng `./drea v` khi còn giữ file gốc. Hai lỗi đã sửa hôm đó từng khiến archive không giải được: cột timestamp micro giây bị ngắt từ 6 giờ trở lên, và cột số thập phân có giá trị −0,0.

## Tự kiểm lại

| Lệnh | Việc |
|---|---|
| `make test` | 156 test khôi phục, có cả archive bị phá |
| `make test-san` | chạy lại các test đó trên bản dừng ngay ở mọi truy cập sai hay phép tính không xác định |
| `make test-fuzz` | phá bộ giải dưới ASan và UBSan |
| `make fuzz` | fuzz theo độ phủ bằng libFuzzer, cần clang |
| `make test-heavy` | file 4 GB với trần RAM 500 MB |
| `make demo` | so với gzip, zstd, lz4 |
| `make bench-max-check` | tải 127 file có SHA-256, nén lại, so hash với bản đã công bố |

Lần chạy đầy đủ gần nhất của `bench-max-check` là [trên ARM64](plans/reports/benchmark-261227-2030-pied-piper-arm64-max-check-report.md): 254 archive, trùng hết với bản công bố trên x86-64.

## Bài toán đang mở

1. **Tốc độ** của chế độ tỷ lệ cao.
2. **Chạy thử trên máy big-endian thật.** Máy giả lập đã đạt.
3. **Dữ liệu thật** cho mọi loại, từ nhiều nguồn hơn.

Mốc cần vượt cho từng mục ở [ROADMAP.md](ROADMAP.md).

## Đóng góp

Có ích nhất là một file làm drea hỏng, hoặc một phép đo cho thấy số ở đây sai. Hai việc này không cần thủ tục gì. Đóng góp mã cần đồng ý với [CLA](CLA.md), vì dự án có bán giấy phép thương mại. Cách làm ở [CONTRIBUTING.md](CONTRIBUTING.md).

Kết quả âm cũng được giữ lại kèm số đo trong `docs/` và `plans/reports/`, để lần thử sau bắt đầu từ phép đo chứ không từ đầu.

## Giấy phép

[PolyForm Noncommercial 1.0.0](LICENSE). Được dùng, sửa và chia sẻ cho mục đích phi thương mại. Đây không phải giấy phép mã nguồn mở theo định nghĩa của OSI, vì có giới hạn mục đích sử dụng.

- **Dùng cho kinh doanh:** xem [COMMERCIAL.md](COMMERCIAL.md), liên hệ minhdatplus@gmail.com.
- **Phiên bản cũ của pied-piper:** tới và gồm commit `2869ba1` vẫn theo [MIT](LICENSES/MIT.txt).
- **Mã bên thứ ba:** xem [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).

drea không liên quan tới HBO hay loạt phim *Silicon Valley*.

Required Notice: Copyright (c) 2026 Alex (minhdatplus@gmail.com)
