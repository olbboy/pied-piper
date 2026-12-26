# Chế độ tỷ lệ cao: `-x` và các codec `mp3`, `jpg`, `zip`

Tài liệu này mô tả phần thêm vào sau khi đối chiếu với [dx-audio](https://github.com/nclamvn/dx-audio). Số đo nằm ở [báo cáo](../plans/reports/benchmark-261225-1130-pied-piper-context-mixing-mp3-verify-report.md).

Mã được viết mới hoàn toàn. dx-audio và packMP3 dùng LGPL, nên không dòng nào được chép từ hai dự án đó. Ý tưởng chung (tháo lớp Huffman, trộn nhiều dự đoán, tự giải thử sau khi nén) là kiến thức công khai. Bảng mã Huffman của MP3 thuộc về chuẩn, lấy từ bản public domain của dr_mp3.

## Khi nào dùng

| Lệnh | Tốc độ mỗi luồng | Dùng khi |
|---|---|---|
| `pp c` | như trước | dữ liệu nóng, đường truyền nhanh |
| `pp c -x` | khoảng 0,2–0,9 MB/s, **giải nén chậm gần như nén** | lưu trữ lâu dài, đọc lại hiếm |
| `pp c file.mp3` | khoảng 0,14 MB/s cả hai chiều | file MP3, được nhận ra theo nội dung |

Không có `-x` thì codec `ts`, `lz` và `vid` vẫn ghi container v2. Riêng `ts` đã đổi cách ghi block từ 26/12/2026: `pp` cũ báo block hỏng khi gặp archive mới, còn archive cũ vẫn đọc được.

Tương tự với `pp c anh.jpg` và `pp c tailieu.docx`: khoảng 0,2 MB/s với JPEG (Lepton khoảng 8 MB/s), còn với zip là khoảng 0,1 MB/s tính theo dữ liệu đã bung. File trên 8 MB không được tự chọn hai codec này; `pp` in một dòng nhắc và dùng `lz`.

## Trộn context thay vì chọn một context

Codec cũ xem mỗi quyết định nhị phân dưới **một** context. Chọn context hẹp thì thống kê loãng, chọn rộng thì mất thông tin; tài liệu `vid` đã đo đúng hiện tượng ấy khi tăng từ 32 lên 96 context. Trộn thoát khỏi thế lưỡng nan đó: khoảng 20 context cùng dự đoán, một mạng nhỏ học trọng số ngay trong lúc chạy, và context nào đang loãng thì tự mất tiếng nói.

`src/cm.h` là phần dùng chung:

- mỗi ô là xác suất 22 bit cộng bộ đếm 10 bit, học nhanh lúc đầu rồi chậm dần;
- nhiều bộ trọng số được chọn theo các ngữ cảnh khác nhau, một tầng trộn cuối gộp chúng lại;
- hiệu chỉnh cuối (APM) sửa độ lệch có hệ thống của xác suất;
- **toàn bộ là số nguyên**. Bộ giải phải lặp lại đúng từng phép tính của bộ nén, nên dấu phẩy động là rủi ro: đổi compiler hay cờ build là có thể hỏng archive.

| Phương pháp | File | Thêm gì trên phần chung |
|---|---|---|
| `cm` | `codec_cm.c` | context theo 0–8 byte trước, theo từ, theo bản ghi (tự dò độ dài tới 4096), match model |
| `csv` | `codec_csv.c` | bảng ghi bằng chữ, mã hoá theo từng cột, xem dưới |
| `tsx` | `codec_tsx.c` | tự dò tới 64 cột; mỗi cột có bộ dự đoán bình phương tối thiểu tự cập nhật |
| trộn trên lưới | `ts_mix.c` | cột cảm biến trên lưới của nó, xem dưới |
| `vidx` | `codec_vidx.c` | hai khung tham chiếu, 10 bộ dự đoán trộn theo sai số lân cận |
| `mp3` | `codec_mp3.c` | xem dưới |

Với `-x`, mỗi block thử cả phương pháp nhanh lẫn chậm rồi giữ bản nhỏ nhất, kể cả "để nguyên". Một byte đầu block ghi phương pháp đã chọn, nên tệ nhất là thêm 1 byte mỗi block.

Riêng `ts` có thêm một bẫy: block `-x` dài gấp tám block thường (524.288 số mỗi cột, so với 65.536). Mô hình `tsx` tự học tiếp nên hợp với block dài, còn các phương pháp nhanh dùng một bộ thông số cho cả block, nên lại kém đi. Vì vậy mỗi cột dài còn được thử thêm một cách: chia thành đoạn 65.536 số, mỗi đoạn nén đúng như chế độ thường (mã 11). Nhờ đó `-x` không còn lớn hơn chế độ thường, ngoài vài byte mỗi cột.

Từ 26/12/2026 mỗi cột còn được thử bằng `ts_mix.c` (mã 12). `tsx` chỉ biết số thập phân; cách này dùng lưới mà `ts_grid.c` tìm ra và dự đoán từ cột khác của `ts_join.c`, cộng hai bộ hồi quy và 18 ngữ cảnh. Phần lệch được mã hoá theo một trong hai cách, bộ nén thử rồi chọn:

- **như một con số:** các bit thấp ghi nguyên nếu chỉ là nhiễu, phần còn lại qua bộ trộn;
- **như một mục trong danh sách:** khi cột chỉ có ít bước nhảy khác nhau. Danh sách ghi trong archive kèm tần suất, hai bên dựng cùng một cây chia đôi theo tần suất, mỗi ngã rẽ là một bit cho bộ trộn.

Cách này làm bảng cảm biến nhỏ thêm 1–6%, đổi lại cột kiểu này giải chậm hơn khoảng 10 lần so với cách nhanh ([báo cáo](../plans/reports/benchmark-261226-2330-pied-piper-ts-mix-report.md)).

**Nhiều luồng và AVX2.** Các cột của một bảng được giải gối đầu nhau: cột sau chạy cách các cột nó cần vài nghìn hàng, nên bảng nhiều cột tận dụng được mọi nhân ([báo cáo](../plans/reports/benchmark-261227-0030-pied-piper-ts-x-restore-report.md)). Vòng lặp trong cùng của `cm`, bộ trộn và bộ hồi quy có bản AVX2 (`cm_avx2.h`), được chọn lúc chạy. Bản C thường ra đúng cùng kết quả; đặt biến môi trường `PP_PLAIN=1` để ép dùng nó, bộ test dùng cách này để so hai bản.

## Bảng CSV

Với `-x`, block nào trông như bảng thì được mã hoá theo từng cột. Nhận ra bằng nội dung, không cần đuôi `.csv`: dấu phân cách là phẩy, chấm phẩy, tab hoặc `|`, và ít nhất 90% số hàng có cùng số ô.

**Văn bản vẫn là văn bản.** Đổi sang số rồi nén nghe hợp lý, nhưng đo trên log thật thì lớn hơn, và còn phải nhớ cách viết: `0.50`, `1e-3`, ô trống. Ở đây mỗi ô được giữ nguyên từng ký tự, chỉ đổi thứ tự:

1. Mỗi ô trước hết là một câu hỏi: có đúng như dự đoán không? Dự đoán là ô phía trên, hoặc bước kế tiếp của đồng hồ hay bộ đếm. Đồng hồ đều đặn gần như không tốn gì, kể cả qua nửa đêm và năm mới.
2. Nếu không đúng, ô được mã hoá từng ký tự. Ngữ cảnh gồm ô phía trên, ô cùng hàng ở hai cột biến động giống nó nhất, và **chữ số kế tiếp theo giá trị dự đoán**.
3. Giá trị dự đoán đến từ một bộ bình phương tối thiểu số nguyên, nhìn vài hàng trước, hai cột kia, và cùng giờ hôm trước.
4. Cột nào là tích hay thương của hai cột khác, như công suất bằng áp nhân dòng, thì được nhận ra và dùng làm dự đoán.

Hàng lệch số ô, ngoặc kép có dấu phẩy bên trong, CRLF, dòng cuối thiếu xuống dòng, block cắt giữa hàng đều khôi phục đúng từng byte. Bảng toàn chữ thì thử thêm cả `cm` rồi giữ bản nhỏ hơn. File có xuống dòng nằm trong ô ở quá nhiều hàng không được nhận là bảng, và đi qua `cm` như trước.

RAM khi nén vào khoảng 20–25 lần cỡ block nếu bảng gồm toàn ô rất ngắn, nên cẩn thận với `-b 64` nhiều luồng.

## Codec MP3

MP3 là hệ số tần số đã lượng tử, ghi bằng bảng Huffman cố định từ đầu thập niên 1990. Codec tháo lớp Huffman, mã hoá lại hệ số bằng mô hình trộn, và khi giải nén thì dựng lại đúng luồng Huffman gốc.

**Phần khác biệt so với packMP3 và dx-audio là đoán bằng tín hiệu.** Hai dự án đó dự đoán *độ lớn* của hệ số từ các hệ số lân cận, còn *dấu* gần như phải lưu nguyên, vì dấu của phép biến đổi MDCT trông như tung đồng xu. Nhưng dấu chỉ ngẫu nhiên khi nhìn từng hệ số riêng lẻ. `mp3_predict.c` làm như sau:

1. chạy ngược filterbank từ các hệ số đã giải, được 32 dải tín hiệu theo thời gian;
2. khớp một bộ dự đoán tuyến tính bậc 32 (Burg) trên 24 granule gần nhất của mỗi dải;
3. kéo dài tín hiệu sang granule sắp mã hoá;
4. chạy xuôi filterbank, được một ước lượng **có dấu** cho từng hệ số.

Với âm thanh có cao độ, ước lượng này đoán đúng dấu nhiều hơn hẳn 50%. Với tiếng ồn thì nó không giúp gì, và bộ trộn học được điều đó.

**Phần thứ hai là tìm đoạn nghe giống.** Nhạc lặp lại, nhưng bit thì không: cùng một nhịp trống rơi vào vị trí khác trong granule là ra hệ số khác. Codec giữ phác thảo phổ (32 dải) của tối đa 16.384 granule mỗi kênh, tìm quãng cũ giống hiện tại nhất, rồi lấy phần tiếp theo của quãng đó làm tham chiếu. Việc tìm chạy hai lần: tầm ngắn cho vòng lặp ngắn, tầm dài cho cả câu nhạc.

File hỏng, bị cắt, nối nhau hay lẫn rác vẫn khôi phục đúng từng byte: khung nào không dựng lại được chính xác thì đi qua đường mã hoá byte thường.

## Codec JPEG

`jpg_parse.c` tháo ảnh thành phần đầu file, hệ số DCT, và vài lựa chọn của bộ nén mà hệ số không cho biết (bit đệm, chỗ cắt chuỗi khối rỗng). Dựng lại không trúng byte nào thì cắt ngay tại đó, phần sau đi như byte thường.

`codec_jpg.c` mã hoá hệ số theo thứ tự: 49 hệ số bên trong, hàng đầu, cột đầu, cuối cùng mới tới DC. Mỗi vị trí tần số có một bộ dự đoán bình phương tối thiểu cho **giá trị có dấu**, lấy từ bốn khối lân cận, độ liên tục qua biên khối, độ sáng ở cùng chỗ và kênh màu kia. Nhờ vậy đoán được cả dấu, thứ mà các bộ nén JPEG khác thường lưu gần như nguyên.

## Zip, docx, gzip, PNG

`codec_pack.c` tìm JPEG và luồng deflate ở bất cứ đâu trong block, tháo tới 6 lớp lồng nhau. Kết quả gồm ba phần: một **bản kế hoạch** ghi cách ghép lại, một **văn bản** gồm mọi byte thường và mọi nội dung đã bung, và luồng số học chứa hệ số JPEG cùng sai lệch deflate. Dữ liệu trông như ngẫu nhiên (video, mã hoá) được để riêng, không phí thời gian mô hình hoá.

`codec_dfl.c` chạy lại cách tìm của zlib trên nội dung đã có và chỉ ghi chỗ luồng thật khác đi. File do zlib tạo tốn vài byte.

7-Zip, Zopfli và libdeflate mức cao không tìm kiểu đó. Chúng tính xem đi đường nào qua block thì tốn ít bit nhất theo bảng mã. `dfl_path.c` làm lại đúng phép tính ấy: bảng mã của block được ghi trước, rồi cả hai bên cùng tìm đường ngắn nhất trên nội dung. Khi nhiều đường ngang nhau, mỗi bộ nén có một thói quen riêng; codec biết bảy luật và ghi lại luật nào hợp nhất. Cách nào cho ít byte hơn thì dùng cách đó.

### File Office

docx, xlsx và pptx nào cũng chép lại cùng một bộ theme, kiểu chữ và tên thẻ. `office_dict.h` chứa sẵn phần chung đó (18–30 KB cho mỗi loại). Mô hình đọc nó trước khi bắt đầu, nên file nhỏ không phải kể lại từ đầu. Mất thêm 0,1–0,5 giây cho mỗi chiều.

Với các file này, mô hình byte còn biết mình đang ở đâu trong XML (`cm_xml.h`): thẻ nào đang mở, thuộc tính nào, và lần trước cùng chỗ đó đã ghi gì. JPEG, PNG và zip thường không dùng phần này, archive của chúng không đổi.

### Đoạn lặp dài và giới hạn an toàn

Khi một đoạn đã lặp đúng 1.600 byte, codec ghi nó còn lặp bao xa rồi chép cả đoạn, không chạy mô hình. Ảnh chụp màn hình phần lớn là như vậy.

Một block n byte được bung ra tối đa 128n + 16 MB. Trong đó số byte phải chạy qua mô hình vẫn không quá 25n + 4 MB, và không gì vượt 256 MB. Nhờ vậy file độc không kéo dài được phần tốn thời gian. File Office luôn dùng cách này; file khác chỉ dùng khi bung quá 24n + 4 MB.

Adler-32, CRC-32, kích thước và mục lục của zip, CRC của khung PNG đều tính lại từ nội dung nên không lưu.

Với `-x`, codec tổng quát cũng thử cách này, nên file tar chứa ảnh hay docx vẫn có lãi.

## Kiểm tra archive

```bash
pp t file.pp              # giải thử, kiểm CRC, không ghi gì
pp v file.pp goc.dat      # so từng byte với bản gốc
pp c --verify in out.pp   # nén xong đọc lại từ đĩa và so với gốc
```

`--verify` bật sẵn cho `-x`, `mp3`, `jpg` và `zip`. Mô hình thích nghi phức tạp hơn nhiều so với LZ, nên lời hứa lossless cần được kiểm trên chính file của bạn chứ không chỉ trên bộ test. Nếu kiểm thất bại, `pp` xoá archive và thoát khác 0. Tắt bằng `--no-verify` thì thời gian giảm khoảng một nửa.

## Container v3

Giống v2, khác ở hai điểm: số phiên bản là 3, và mỗi payload bắt đầu bằng một byte phương pháp.

| Mã | 0 | 1 | 2 | 3 | 4 | 5 | 6 | 7 | 8 | 9 | 10 | 11 | 12 |
|---|---|---|---|---|---|---|---|---|---|---|---|---|---|
| Phương pháp | để nguyên | `ts` | `cm` | `tsx` | `vid` | `vidx` | `mp3` | JPEG/zip | `csv` | bảng `ts` | cột đoán từ cột khác | cột chia đoạn | cột trộn trên lưới |

Bản `pp` cũ từ chối file v3 bằng thông báo rõ ràng. Bản đã biết v3 nhưng chưa biết mã 8 trở lên thì báo block hỏng, nên archive CSV và bảng mới cần `pp` mới để giải. Block vẫn độc lập với nhau, nên song song và truy cập ngẫu nhiên vẫn còn. `-b` đổi cỡ block từ 1 tới 64 MB (mặc định 4, riêng `jpg` và `zip` là 64 để lấy trọn file): block lớn cho file nhỏ hơn, đổi lại ít việc để chia luồng và tốn RAM hơn.

## Bộ test

| Lệnh | Kiểm gì |
|---|---|
| `make test` | round-trip của mọi codec và chế độ, MP3 nhiều kiểu kể cả file hỏng, chạy 1 và 4 luồng ra cùng byte, JPEG/zip/PNG và 28 kiểu bảng CSV tự sinh, lành và hỏng, 640 archive bị làm hỏng |
| `make test-fuzz` | bộ giải v3 dưới ASan + UBSan với block bị phá ngẫu nhiên |
| `make test-san` | mọi test ở trên, chạy trên bản có ASan và UBSan |
| `make fuzz` | bốn bộ libFuzzer: bộ giải block, bộ đọc archive, khứ hồi, và lớp đóng gói JPEG/zip |
| `make bench-max` | tải corpus theo SHA-256 rồi đo |
| `make bench-max-check` | nén lại và so hash từng archive với bản đã công bố |
