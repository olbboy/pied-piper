# Chế độ tỷ lệ cao: `-x` và các codec `mp3`, `jpg`, `zip`

Tài liệu này mô tả phần thêm vào sau khi đối chiếu với [dx-audio](https://github.com/nclamvn/dx-audio). Số đo nằm ở [báo cáo](../plans/reports/benchmark-261225-1130-pied-piper-context-mixing-mp3-verify-report.md).

Mã được viết mới hoàn toàn. dx-audio và packMP3 dùng LGPL, nên không dòng nào được chép từ hai dự án đó. Ý tưởng chung (tháo lớp Huffman, trộn nhiều dự đoán, tự giải thử sau khi nén) là kiến thức công khai. Bảng mã Huffman của MP3 thuộc về chuẩn, lấy từ bản public domain của dr_mp3.

## Khi nào dùng

| Lệnh | Tốc độ mỗi luồng | Dùng khi |
|---|---|---|
| `drea c` | như trước | dữ liệu nóng, đường truyền nhanh |
| `drea c -x` | khoảng 0,2–0,9 MB/s, **giải nén chậm gần như nén** | lưu trữ lâu dài, đọc lại hiếm |
| `drea c file.mp3` | khoảng 0,14 MB/s cả hai chiều | file MP3, được nhận ra theo nội dung |

Không có `-x` thì codec `ts`, `lz` và `vid` vẫn ghi container v2. Riêng `ts` đã đổi cách ghi block từ 26/12/2026: `pp` cũ báo block hỏng khi gặp archive mới, còn archive cũ vẫn đọc được.

Tương tự với `drea c anh.jpg` và `drea c tailieu.docx`: khoảng 0,16 MB/s với JPEG trên máy Intel có AVX2 (Lepton khoảng 8 MB/s), còn với zip là khoảng 0,1 MB/s tính theo dữ liệu đã bung. File trên 8 MB không được tự chọn hai codec này; `drea` in một dòng nhắc và dùng `lz`.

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

**Nhiều luồng và AVX2.** Các cột của một bảng được giải gối đầu nhau: cột sau chạy cách các cột nó cần vài nghìn hàng, nên bảng nhiều cột tận dụng được mọi nhân ([báo cáo](../plans/reports/benchmark-261227-0030-pied-piper-ts-x-restore-report.md)). Vòng lặp trong cùng của `cm`, bộ trộn và bộ hồi quy có bản AVX2 (`cm_avx2.h`), được chọn lúc chạy. Bản C thường ra đúng cùng kết quả; đặt biến môi trường `DREA_PLAIN=1` để ép dùng nó, bộ test dùng cách này để so hai bản.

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

`codec_jpg2.c` mã hoá hệ số theo thứ tự: 49 hệ số bên trong, hàng đầu, cột đầu, cuối cùng mới tới DC. Mỗi vị trí tần số có một bộ dự đoán bình phương tối thiểu cho **giá trị có dấu**, lấy từ bốn khối lân cận, độ liên tục qua biên khối, độ sáng ở cùng chỗ và kênh màu kia. Nhờ vậy đoán được cả dấu, thứ mà các bộ nén JPEG khác thường lưu gần như nguyên.

Từ 02/01/2027, mô hình biết thêm năm điều. Mỗi ngữ cảnh nhớ gần đây ra bao nhiêu bit 0 và bit 1, rồi học xem sau mỗi kiểu lịch sử thường tới gì. Khối mở đầu giống một khối trước đó thì giá trị tiếp theo được chờ đợi ở đây. Trong vùng 48×40 điểm quanh khối, chỗ nào có viền giống viền khối này thì phần bên trong chỗ đó thành gợi ý. Bit thấp của hệ số lớn cũng được đoán, thay vì ghi thẳng; điều này có lợi khi ảnh từng được nén JPEG trước đó, vì khi ấy một số giá trị hay gặp hơn hẳn. Cuối cùng, giá trị có dấu được khớp hai lần: một lần học nhanh, một lần quên chậm.

Mô hình trước đó, `codec_jpg.c`, được giữ lại chỉ để đọc archive cũ. Hai mô hình dùng chung phép biến đổi trong `jpg_dct.c`. Vòng lặp trong cùng của mô hình mới có bản AVX2, và phép so viền dùng lệnh riêng của x86-64 và ARM64; bản C thường ra đúng cùng kết quả ([báo cáo](../plans/reports/benchmark-270102-1645-drea-jpeg-speed-report.md)). Archive có JPEG tạo từ 02/01/2027 cần `drea` mới để giải.

**Dữ liệu kèm theo ảnh.** Hồ sơ màu (ICC) là bảng số nói mỗi mã màu in hoặc hiện ra thành màu gì. `codec_icc.c` đọc xem bảng có mấy chiều, đoán từng số từ các ô kề nó theo mọi chiều, từ kênh vừa đọc và từ bảng cùng dạng ngay trước, rồi chỉ ghi phần đoán sai. Hồ sơ dài bị JPEG cắt thành nhiều đoạn thì được ghép lại trước. Hồ sơ nằm ở đâu trong block cũng được nhận ra, không cần ở trong JPEG. Hồ sơ đời 4 dùng thẻ `mAB ` và `mBA ` chưa có mô hình này. EXIF, XMP và phần của Photoshop đi cùng văn bản, với từ điển `meta_dict.h` biết sẵn những dòng hay gặp. Archive có JPEG hoặc hồ sơ màu tạo từ 01/01/2027 cần `drea` mới để giải; bản cũ hơn báo lỗi.

## Zip, docx, gzip, PNG, GIF

`codec_pack.c` tìm JPEG và luồng deflate ở bất cứ đâu trong block, tháo tới 6 lớp lồng nhau. Kết quả gồm ba phần: một **bản kế hoạch** ghi cách ghép lại, một **văn bản** gồm mọi byte thường và mọi nội dung đã bung, và luồng số học chứa hệ số JPEG cùng sai lệch deflate. Dữ liệu trông như ngẫu nhiên (video, mã hoá) được để riêng, không phí thời gian mô hình hoá.

`codec_dfl.c` chạy lại cách tìm của zlib trên nội dung đã có và chỉ ghi chỗ luồng thật khác đi. File do zlib tạo tốn vài byte. Mức nén được đoán từ 6.000 ký hiệu đầu, rồi kiểm lại ở tối đa 32 chỗ rải khắp luồng: ảnh có thể mở đầu bằng vùng mà mọi mức đều nén như nhau. Mức đang chọn sai ở đâu đó thì các mức khác được thử trên đúng những chỗ ấy.

7-Zip, Zopfli và libdeflate mức cao không tìm kiểu đó. Chúng tính xem đi đường nào qua block thì tốn ít bit nhất theo bảng mã. `dfl_path.c` làm lại đúng phép tính ấy: bảng mã của block được ghi trước, rồi cả hai bên cùng tìm đường ngắn nhất trên nội dung. Khi nhiều đường ngang nhau, mỗi bộ nén có một thói quen riêng; codec biết bảy luật và ghi lại luật nào hợp nhất. Cách nào cho ít byte hơn thì dùng cách đó. Để biết điều này, bộ nén chạy thử luật trước, rồi chạy thử cách của zlib và bỏ ngang khi nó đã lớn hơn. Lượt thắng được ghi lại rồi phát lại, nên không phải nén lần thứ ba.

### PNG

File PNG được nhận ra nguyên vẹn, kể cả khi nằm trong docx hay zip. Mọi phần ngoài điểm ảnh vào chung văn bản, không kèm CRC. Điểm ảnh thì có mô hình riêng, `codec_pix.c`:

- **Gỡ bộ lọc của PNG trước.** Mô hình nhìn thấy giá trị thật của điểm ảnh, không phải phần hiệu. Bộ lọc của mỗi hàng được đoán theo luật của libpng, thường tốn rất ít.
- **Hai loại dự đoán trộn với nhau.** 20 ngữ cảnh nhớ xem quanh những điểm ảnh như thế này thường gặp giá trị nào. Tám phép ngoại suy, trong đó có một bộ bình phương tối thiểu, đoán giá trị là bao nhiêu và thường lệch bao xa.
- **Vùng phẳng và đoạn lặp đi nhanh.** Khi các điểm lân cận giống hệt nhau, cả điểm ảnh chỉ là một quyết định có hay không. Bộ nhớ dùng chung cho mọi ảnh trong block, nên ảnh thứ hai được lợi từ ảnh thứ nhất.
- **Ảnh chụp có mô hình gọn riêng** (`pix_photo.h`). Ảnh chụp có nhiễu nên hầu như không cụm điểm nào lặp lại, và phần lớn 20 ngữ cảnh không giúp gì. Mô hình này giữ các phép ngoại suy, chỉ hỏi 6 ngữ cảnh, và ở nửa cao của giá trị thì bỏ qua những bit mà dự đoán đã chắc hơn 1.024 lần. Nó được dùng khi ảnh có từ 16.384 điểm và quá nửa số cặp (điểm bên trái, điểm phía trên) chưa gặp gần đây; ảnh xám xét thêm hai điểm nữa. Archive ghi rõ ảnh nào dùng mô hình nào.
- **Bảng màu được xếp lại theo độ sáng**, nên hai số cạnh nhau là hai màu gần nhau và đoán được bằng số.

Mô hình hiểu mọi loại màu và độ sâu từ 1 tới 16 bit. Ảnh interlace, hoặc file có CRC sai hay điểm ảnh không hợp lệ, đi đường cũ. PNG ghi hoạ tiết thẳng vào phần hiệu của bộ lọc (chưa gặp ở ảnh thật nào đã đo) sẽ nén kém hơn trước.

### GIF

GIF nén điểm ảnh bằng LZW: mỗi mã thay cho một chuỗi điểm ảnh đã gặp. `gif_lzw.c` gỡ lớp đó ra, điểm ảnh đi vào mô hình của PNG có bảng màu, kể cả ảnh interlace và ảnh động. Bộ nén GIF chỉ có vài chỗ được tự chọn, nên chỉ cần ghi lại những chỗ đó: xoá bảng mã khi nào, mã nào ngắn hơn mức có thể, và dữ liệu cắt thành khối bao nhiêu byte. Khung nào không dựng lại được y hệt thì giữ nguyên khung đó, các khung khác vẫn được mở. File có các khối dài ngắn khác nhau chưa mở được.

### File Office

docx, xlsx và pptx nào cũng chép lại cùng một bộ theme, kiểu chữ và tên thẻ. `office_dict.h` chứa sẵn phần chung đó (18–30 KB cho mỗi loại). Mô hình đọc nó trước khi bắt đầu, nên file nhỏ không phải kể lại từ đầu. Mất thêm 0,1–0,5 giây cho mỗi chiều.

Với các file này, mô hình byte còn biết mình đang ở đâu trong XML (`cm_xml.h`): thẻ nào đang mở, thuộc tính nào, và lần trước cùng chỗ đó đã ghi gì. JPEG, PNG và zip thường không dùng phần này, archive của chúng không đổi.

Với bảng tính, `cm_grid.h` cho mô hình biết thêm hai điều: ô cùng cột ở hàng trên ghi gì, và con số sắp tới sẽ là bao nhiêu nếu nó tăng đều, như số hàng, địa chỉ ô, hay số thứ tự của chuỗi chữ. Trước đây các đoạn XML dài còn bị đoán là dữ liệu có hàng dài cố định, nên mô hình bỏ mất phần hiểu XML đúng ở những bảng tính lớn; nay file Office không bị đoán như vậy nữa.

### Đoạn lặp dài và giới hạn an toàn

Khi một đoạn đã lặp đúng 1.600 byte, codec ghi nó còn lặp bao xa rồi chép cả đoạn, không chạy mô hình. Ảnh chụp màn hình phần lớn là như vậy.

Một block n byte được bung ra tối đa 128n + 16 MB. Trong đó số byte phải chạy qua mô hình vẫn không quá 25n + 4 MB, và không gì vượt 256 MB. Nhờ vậy file độc không kéo dài được phần tốn thời gian. File Office luôn dùng cách này; file khác dùng khi bung quá 24n + 4 MB, hoặc khi hơn 1/8 văn bản nằm trong đoạn lặp dài. Trường hợp sau gồm file PNG lưu từ Adobe Fireworks, vốn chứa mọi lớp vẽ mà phần lớn là trống, và các gói có một file nằm ở hai chỗ.

Adler-32, CRC-32, kích thước và mục lục của zip, CRC của khung PNG đều tính lại từ nội dung nên không lưu.

Với `-x`, codec tổng quát cũng thử cách này, nên file tar chứa ảnh hay docx vẫn có lãi.

## Trọng số bfloat16

Từ 29/12/2026, và nén chặt hơn từ 31/12/2026. Khác các codec trên, phần này nhanh. Có hai cách mã hoá, và mỗi khối ghi rõ mình dùng cách nào:

- **Tra bảng** (phương pháp 15, mặc định): Qwen2.5-3B-Instruct, 6,17 GB, nén trong 1,7 giây và giải trong 0,9 giây trên 18 luồng khi không ghi kết quả ra đĩa; một luồng là 359 và 945 MB mỗi giây.
- **Mô hình** (phương pháp 13, khi gọi `-x`): file nhỏ hơn 0,12% trên mô hình đó, nén và giải chậm hơn nhiều lần.

Phương pháp 14 là cách tra bảng của hai ngày 29 và 30/12/2026: một bảng cho cả khối, không xét hàng và cột. Bộ nén không ghi nó nữa, bộ giải vẫn đọc.

Phần không phải trọng số đi qua `lz` và chậm như `lz`. Nó nằm ở đây vì dùng chung container v3 và bộ mã số học của `cm.h`. Trên sáu mô hình khác, 21,3 GB, mặc định lớn hơn `-x` 0,10%. Số đo ở [báo cáo sáu mô hình mới nhất](../plans/reports/benchmark-270101-0025-drea-bf16-six-models-row-column-zipnn-report.md), [báo cáo tra bảng theo hàng và cột](../plans/reports/benchmark-261231-2210-drea-bf16-row-column-default-report.md), [báo cáo đường nhanh](../plans/reports/benchmark-261229-1222-drea-bf16-fast-path-report.md), [báo cáo sáu mô hình](../plans/reports/benchmark-261229-0451-drea-bf16-six-models-zipnn-report.md) và [báo cáo đầu tiên](../plans/reports/benchmark-261229-0251-drea-bf16-weights-codec-report.md).

**Dữ liệu.** Một file safetensors gồm 8 byte độ dài, một header JSON kể tên, kiểu, kích thước và vị trí từng tensor (mảng số nhiều chiều), rồi dữ liệu các tensor nối nhau. Một trọng số bfloat16 là nửa trên của một số float32: 1 bit dấu, 8 bit số mũ, 7 bit phần lẻ.

**Ý tưởng chung.** Trong ma trận đã huấn luyện, dấu và 5 bit thấp của phần lẻ gần như ngẫu nhiên, nên cả hai cách đều chép nguyên: 6 bit mỗi trọng số. Phần còn lại, gồm số mũ và hai bit cao của phần lẻ, mới nén được.

**Tra bảng.** Số mũ và hai bit cao của phần lẻ ghép thành một ký hiệu 10 bit. Mỗi bảng đếm xem từng ký hiệu xuất hiện bao nhiêu lần, rồi chia 4.096 trạng thái của bộ mã cho các ký hiệu theo đúng tỉ lệ đó: ký hiệu hay gặp có nhiều trạng thái nên tốn ít bit. Cách mã hoá này tên là tANS (hệ số bất đối xứng dạng bảng): mỗi trọng số chỉ cần một lần tra bảng và vài phép dịch bit, không có phép nhân hay ô xác suất nào phải cập nhật. Hai trạng thái chạy xen kẽ, một cho trọng số ở vị trí chẵn và một cho vị trí lẻ, để bộ xử lý làm hai trọng số cùng lúc. Bộ nén đi từ trọng số cuối về đầu để bộ giải đi xuôi. Bảng đếm được ghi vào khối.

Mỗi khối có bốn bảng. Hàng và cột của trọng số quyết định nó dùng bảng nào. Ví dụ một hàng có số mũ trung bình 118,3 và một cột lớn hơn mức chung 0,5, thì trọng số ở giao điểm được đoán có số mũ quanh 118,8. Phần nguyên, 118, được trừ khỏi số mũ, nhờ vậy hàng lớn và hàng nhỏ dùng chung được một bảng. Phần lẻ, 0,8, chọn một trong bốn bảng. Hai số trung bình ấy gọi là thang của hàng và thang của cột, tính đến một phần tám số mũ và ghi trong khối. Thang của cột chỉ được ghi khi đoạn có từ 8 hàng trở lên và phần tiết kiệm ước lượng được lớn hơn phần phải ghi thêm.

Cách này coi sáu bit của mọi trọng số là nhiễu, kể cả của số 0, vô cực và NaN. Vì vậy khối nào có hơn một trọng số như thế trong 1.024 trọng số thì bộ nén chuyển sang mô hình.

**Mô hình.** Số mũ đoán được từ vị trí: mỗi hàng có một thang (trung bình độ lớn của hàng, tính theo 1/16 số mũ), mỗi cột có một thang lệch so với trung bình chung, và tổng hai thang cho biết số mũ nhiều khả năng nhất. Bộ mã hỏi lần lượt "có phải số mũ này không?" theo thứ tự từ dễ gặp đến hiếm gặp, tối đa 24 câu, mỗi câu một ô xác suất tự học; ngoài 24 giá trị đó thì số mũ đi qua một cây 8 bit, cũng tự học. Hai bit cao của phần lẻ được mã hoá theo câu trả lời vừa rồi.

Số 0, vô cực và NaN (số mũ toàn bit 0 hoặc toàn bit 1) là ngoại lệ: sáu bit còn lại của chúng không ngẫu nhiên, nên cũng đi qua ô xác suất, và các thang không tính đến chúng. Nhờ vậy ma trận thưa nhỏ hơn so với đường `lz`.

Tensor đúng kiểu bfloat16 nhưng chưa từng được huấn luyện thì không có nhiễu: toàn một hằng số, mặt nạ 0 và 1, trọng số đổi lên từ ít bit hơn. Bộ nén nhận ra chúng bằng một phép đếm: hai trọng số lấy từ nhiễu trùng sáu bit với nhau 1 lần trong 64; đoạn nào trùng nhiều gấp ba mức đó, hoặc chỉ gồm số 0, vô cực và NaN, thì được để như byte thường và đi qua `lz`. Bộ giải không cần biết điều này.

**Trọng số lặp lại.** Trọng số ngẫu nhiên nhưng lặp lại y hệt ở gần nhau (mọi hàng giống nhau, hai tensor giống nhau dưới 1 MB đứng cạnh nhau) và bảng mã hoá vị trí hình sin: sáu bit của chúng trông như nhiễu nên cả hai cách đều chép nguyên, trong khi `lz` thấy được chỗ lặp. Với `-x`, bộ nén đếm xem bao nhiêu byte của khối nằm trong một đoạn từ 16 byte trở lên đã có trước đó trong khối; hơn 1/4 khối như vậy thì mô hình tổng quát của `lz -x` được thử thêm, và file 600 hàng giống nhau còn 930 byte thay vì 398.727. Không có `-x`, hoặc lặp ít hơn thế, thì dùng `-k lz`. Trong sáu mô hình đã đo, khối lặp nhiều nhất lặp 20,8%, nên không khối nào chạm ngưỡng này: hạ ngưỡng xuống 1/16 làm `-x` nhỏ thêm 0,035% nhưng chậm gấp 2,4 lần.

**Một khối tự mô tả.** Khối được cắt theo byte, không theo tensor, nên nó ghi sẵn mình chứa gì. Các số ghi 7 bit mỗi byte, phần thấp trước.

Sau byte phương pháp 15 (tra bảng):

1. Số đoạn, rồi với mỗi đoạn: `độ dài × 2 + loại`. Loại 0 là byte thường (độ dài tính bằng byte). Loại 1 là trọng số (độ dài tính bằng số trọng số), kèm chiều rộng hàng, cột của trọng số đầu tiên, và một byte bằng 1 nếu các cột có thang.
2. `số byte × 2 + cách ghi`, rồi byte thường của mọi đoạn: để nguyên, hoặc nén bằng `lz` nếu cách ghi là 1.
3. Thang của mọi hàng, nối liền qua các đoạn, là một luồng ký hiệu 10 bit dùng một bảng. Mỗi giá trị là thang của hàng trừ thang của hàng trước trong cùng đoạn, cộng 512; hàng đầu của đoạn trừ cho 1.024. Thang tính theo phần tám số mũ, modulo 2.048. Hàng bị cắt ở đầu hay cuối đoạn vẫn có một thang.
4. Nếu có đoạn mà các cột có thang: thang của các cột ấy, cộng 512, cũng là một luồng dùng một bảng.
5. Các trọng số, nối liền qua các đoạn, là một luồng dùng bốn bảng. Gọi `t` là thang của hàng cộng thang của cột cộng 512 (không có thang cột thì tính là 0): trọng số dùng bảng `(t >> 1) & 3`, và ký hiệu được ghi là ký hiệu thật trừ `(t >> 3) × 4 − 768`, modulo 1.024.
6. 6 bit cho mỗi trọng số, xếp liền từ bit thấp của từng byte.

Một luồng ký hiệu gồm:

- Từng bảng đếm: số ký hiệu có mặt, rồi với mỗi ký hiệu theo thứ tự tăng dần là khoảng cách tới ký hiệu trước và số trạng thái của nó. Tổng phải đúng 4.096; bảng không có ký hiệu nào thì chỉ ghi số 0. Từ bảng đếm, hai phía dựng cùng một bảng trạng thái: đi qua các ký hiệu theo thứ tự tăng dần, mỗi trạng thái của ký hiệu đặt cách trạng thái vừa đặt 2.563 ô, vòng lại ở 4.096. Bước 2.563 và thứ tự này là một phần của định dạng.
- Hai trạng thái cuối của bộ nén (2 byte mỗi cái), một byte cho biết bao nhiêu bit đầu luồng là đệm, số byte của luồng, rồi luồng bit.

Phương pháp 14 khác ở bốn điểm: mỗi đoạn chỉ có `độ dài × 2 + loại`; không có mục 3 và 4; các trọng số dùng một bảng và ký hiệu ghi nguyên; bảng có 16.384 trạng thái, đặt cách nhau 10.243 ô.

Bộ giải từ chối khối nếu bảng không cộng đủ số trạng thái, nếu luồng bit không được dùng hết đúng tới bit cuối, nếu hai trạng thái không trở về điểm xuất phát của bộ nén, hoặc nếu độ dài các phần không khớp nhau.

Sau byte phương pháp 13 (mô hình):

1. Số đoạn, rồi với mỗi đoạn: `độ dài × 2 + loại`. Loại 0 là byte thường (độ dài tính bằng byte). Loại 1 là trọng số (độ dài tính bằng số trọng số), kèm chiều rộng hàng, cột của trọng số đầu tiên, và một byte bằng 1 nếu các cột có thang.
2. Số byte của vùng 6 bit ở mục 4.
3. `số byte × 2 + cách ghi`, rồi byte thường của mọi đoạn trong chừng ấy byte: để nguyên, hoặc nén bằng `lz` nếu cách ghi là 1. Đây là header của file và các tensor kiểu khác.
4. 6 bit cho mỗi trọng số không phải ngoại lệ, xếp liền từ bit thấp của từng byte.
5. Một luồng mã số học: thang các cột của đoạn (nếu có, 8 bit mỗi cột), rồi với mỗi hàng hoặc phần hàng là thang của hàng (12 bit), tiếp theo là số mũ và hai bit phần lẻ của từng trọng số, cùng sáu bit còn lại của các ngoại lệ.

Bộ giải không đọc header safetensors. Bộ đọc header chỉ chạy lúc nén: header sai hay lạ thì file lớn hơn hoặc đi đường `lz`, không bao giờ sai dữ liệu. Thang của cột tính riêng trong từng khối và chỉ dùng khi đoạn có từ 256 hàng trở lên; ngưỡng này và cỡ khối 4 MB được chọn bằng số đo.

**Khi nào được chọn.** Tự động khi file là safetensors và trọng số bfloat16 chiếm từ nửa file trở lên; `-k bf16` để ép, `-k lz` để tắt. Tensor một chiều, hoặc có hàng hẹp hơn 128, được coi là hàng 1.024 trọng số và không có thang của cột. Kiểu float16, float32 và định dạng GGUF chưa được hỗ trợ: chúng đi đường `lz`.

Không có `-x`, mỗi khối thử tra bảng trước; khối nào tra bảng từ chối (không có trọng số, hoặc nhiều số 0, vô cực, NaN) thì dùng mô hình, và nếu cả hai không có lãi thì để nguyên. Với `-x`, mỗi khối chạy cả hai rồi giữ cái nhỏ hơn; mô hình tổng quát của `lz -x` chỉ được thử thêm ở khối có hơn 1/16 là byte thường hoặc hơn 1/4 lặp lại. Trên trọng số đã huấn luyện nó chậm hơn khoảng 80 lần và thua ở 20 trong 24 khối đã thử.

Header của archive vẫn ghi codec `lz`, phiên bản 3. Không có mã nào của [dxw](https://github.com/nclamvn/dx-audio/tree/main/dxw) hay dx-audio ở đây; mô hình được viết mới trên `cm.h`.

## Nén theo mô hình gốc

Từ 01/01/2027, với `--base`. Đứng riêng, một trọng số phần lớn là nhiễu. Đặt cạnh mô hình mà nó học tiếp từ đó thì không: việc tinh chỉnh chỉ dời mỗi trọng số đi một chút. Phương pháp 16 ghi mỗi trọng số đã dời bao nhiêu bước, mỗi bước là từ một số bfloat16 tới số kế tiếp. Số đo ở [kết quả các phép thử](../plans/270101-0104-bf16-base/spikes/spike-results.md).

**Ghép tensor.** Theo tên và kích thước. Nếu chỉ khác số hàng, như khi bản tinh chỉnh thêm từ mới vào cuối bảng từ, thì dùng phần hàng chung. Thứ tự tensor trong file không quan trọng. Việc ghép chỉ làm lúc nén: ghép sai thì file lớn hơn, không bao giờ sai dữ liệu.

**Khi nào được chọn.** Mỗi khối được thử cả có và không có bản gốc, rồi giữ cái nhỏ hơn. Khối có hơn 1/4 không tìm thấy trong bản gốc thì đi cách thường, trừ khi có `-x`. Nếu không khối nào cần bản gốc, drea báo như vậy và ghi archive phiên bản 3, giống hệt khi không có `--base`.

**Sau byte phương pháp 16:**

1. Số đoạn, rồi với mỗi đoạn: `độ dài × 2 + loại`. Loại 0 là byte thường, loại 1 là trọng số; cả hai độ dài tính bằng byte. Đoạn trọng số kèm 8 byte: vị trí của nó trong file gốc.
2. CRC-32 của các đoạn file gốc đã dùng, nối liền nhau: 4 byte.
3. Byte thường của mọi đoạn, ghi như mục 2 của phương pháp 15.
4. 128 bảng. Mỗi bảng: số ký hiệu, rồi với mỗi ký hiệu từ 0 trở đi là số phần của nó trong 2.048. Bảng không dùng chỉ ghi số 0.
5. Số byte của các bit thấp, rồi các bit ấy, xếp từ bit thấp của từng byte.
6. Bốn trạng thái cuối của bộ nén (4 byte mỗi cái), số từ 2 byte của luồng, rồi luồng.

**Ký hiệu.** Trọng số được đánh số theo thứ tự giá trị: số dương từ 0 trở lên, số âm từ −1 trở xuống. Lấy số của trọng số trừ số của trọng số gốc, đổi dấu nếu trọng số gốc âm, rồi gập 0, −1, 1, −2, 2 thành 0, 1, 2, 3, 4. Dưới 16 thì đó là ký hiệu; từ 16 trở lên, ký hiệu cho biết bit cao nhất và hai bit kế tiếp, các bit còn lại chép nguyên. Bảng được chọn theo độ lớn của trọng số gốc, mỗi bảng ứng với một phần tư số mũ. Bộ mã là rANS với bốn trạng thái dùng luân phiên.

**Khi bản gốc không khớp.** Cỡ file và CRC header được so trước, CRC của từng khối được so lúc giải. Sai ở đâu cũng báo lỗi và không để lại file ra.

## Kiểm tra archive

```bash
drea t file.drea              # giải thử, kiểm CRC, không ghi gì
drea v file.drea goc.dat      # so từng byte với bản gốc
drea c --verify in out.drea   # nén xong đọc lại từ đĩa và so với gốc
```

`--verify` bật sẵn cho `-x`, `mp3`, `jpg`, `zip` và trọng số bfloat16. Mô hình thích nghi phức tạp hơn nhiều so với LZ, nên lời hứa lossless cần được kiểm trên chính file của bạn chứ không chỉ trên bộ test. Nếu kiểm thất bại, `drea` xoá archive và thoát khác 0. Tắt bằng `--no-verify` thì thời gian giảm khoảng một nửa.

## Lấy vài hàng

```bash
drea index -c 8 bang.drea                     # bảng 8 cột; ghi bang.drea.idx
drea cut --rows 1000:2000 bang.drea ra.f64    # hàng 1000 tới 1999, đếm từ 0
drea cut --rows :10 bang.drea ra.f64          # 10 hàng đầu; "100:" là từ hàng 100 tới hết

drea index -c 8 --time 0:s bang.drea          # cột 0 là giờ, tính bằng giây từ 1970
drea cut --from 2026-07-20 --to 2026-07-21 bang.drea ra.f64
drea cut --from 2026-07-20T06:30+07:00 bang.drea ra.f64    # từ lúc đó tới hết
```

Dùng được cho mọi archive `ts`, có hay không có `-x`, kể cả archive cũ. Archive chỉ có một CRC cho cả file, nên người đọc một phần không biết phần đó có đúng không. `index` giải cả archive một lần, kiểm CRC chung, rồi ghi CRC của từng khối ra file riêng; archive không đổi. Mất chỉ mục thì tạo lại được.

`cut` từ chối, và không để lại file ra, khi thiếu chỉ mục, chỉ mục hỏng hay thuộc archive khác, hoặc khối đọc được không khớp CRC. Khối ngoài khoảng cần lấy không được đọc, nên lỗi ở đó không bị phát hiện: muốn kiểm cả archive thì dùng `drea t`.

**Số cột** phải do bạn cho bằng `-c`: một lần ở `index`, hoặc mỗi lần ở `cut`. Lúc nén drea có tự dò số cột, nhưng để file nhỏ chứ không phải để hiểu bảng: một cột lặp lại sau mỗi 4 số có thể được nén như bảng 4 cột. Dùng số đó thì `cut` có thể trả sai hàng mà không ai biết, nên `index` chỉ in ra để tham khảo. Hàng cuối bị cắt dở không tính là hàng.

**Theo thời gian.** `--time CỘT:ĐƠN_VỊ` cho biết cột nào là giờ, đếm từ 0, và nó đếm gì từ 1970: `s`, `ms`, `us` hay `ns`. `index` in ra giờ đầu và giờ cuối: nếu thấy năm vô lý thì đơn vị sai. Cột đếm thứ khác, như số giây từ lúc bật máy, thì bỏ đơn vị; khi đó `--from` và `--to` là số thường.

- Lấy mọi hàng có `--from` ≤ giờ < `--to`, theo thứ tự trong file. Đồng hồ chạy lùi hay hàng ghi muộn vẫn lấy đúng, chỉ có thể phải đọc thêm khối.
- Ngày viết không kèm múi giờ được hiểu là UTC. Nếu cột ghi giờ địa phương như thể là UTC, cứ viết giờ địa phương và đừng kèm múi giờ.
- Hàng có giờ là NaN hay vô cực không bao giờ được lấy.
- Giờ được so dưới dạng float64, đúng như trong cột. Với `ns`, hai số float64 liền nhau quanh năm 2026 cách nhau 256 ns, nên mốc mịn hơn thế không phân biệt được.
- `cut` tin giờ ghi trong chỉ mục khi chọn khối. Chỉ mục có CRC nên hỏng thì bị phát hiện, còn bị cố ý sửa thì không.
- Khoảng không có hàng nào thì `cut` báo lỗi, không đụng tới file ra, và cho biết archive có từ giờ nào tới giờ nào.

Đơn vị nhỏ nhất phải giải là một khối: 65.536 hàng, ít hơn khi bảng rộng hơn 64 cột; với `-x` là 524.288 hàng, ít hơn khi rộng hơn 16 cột, trừ khi đặt `-b`. Lấy một hàng cũng tốn bằng lấy cả khối, và mọi cột đều được giải. Với `-x`, bảng dưới nửa triệu hàng chỉ có một khối, nên `cut` không nhanh hơn `d`.

File `.idx`, mọi số đều little-endian:

| Trường | Cỡ |
|---|---|
| `DRIX`, phiên bản (2) | 4 + 4 byte |
| cỡ archive; CRC của phần đầu archive tới hết bảng cỡ khối | 8 + 4 byte |
| số cột (0 là chưa cho), số khối | 4 + 4 byte |
| cột giờ, đếm từ 1 (0 là không có), đơn vị (0 không có, 1 `s`, 2 `ms`, 3 `us`, 4 `ns`) | 4 + 4 byte |
| CRC dữ liệu gốc của từng khối | 4 byte mỗi khối |
| giờ sớm nhất và muộn nhất trong khối, float64, chỉ khi có cột giờ | 16 byte mỗi khối |
| CRC của mọi thứ ở trên | 4 byte |

Chỉ mục phiên bản 1 (ngày 29/12/2026) bị từ chối; chạy lại `drea index`.

## Container v4

Chỉ được ghi khi có khối dùng phương pháp 16. Giống v3, khác ở số phiên bản và phần mô tả file gốc trong header: cỡ file (8 byte), CRC-32 của header safetensors (4 byte), độ dài tên (1 byte), tên file không kèm thư mục (tới 255 byte). Tên chỉ để báo cho người dùng biết cần file nào; drea không tự mở file theo tên đó. Bản `drea` cũ từ chối v4 ngay từ header.

## Container v3

Giống v2, khác ở hai điểm: số phiên bản là 3, và mỗi payload bắt đầu bằng một byte phương pháp.

| Mã | 0 | 1 | 2 | 3 | 4 | 5 | 6 | 7 | 8 | 9 | 10 | 11 | 12 | 13 | 14 | 15 | 16 |
|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|
| Phương pháp | để nguyên | `ts` | `cm` | `tsx` | `vid` | `vidx` | `mp3` | JPEG/zip | `csv` | bảng `ts` | cột đoán từ cột khác | cột chia đoạn | cột trộn trên lưới | trọng số bfloat16, mô hình | trọng số bfloat16, một bảng (chỉ còn đọc) | trọng số bfloat16, tra bảng theo hàng và cột | trọng số bfloat16 theo mô hình gốc (chỉ trong v4) |

Bản `pp` cũ từ chối file v3 bằng thông báo rõ ràng. Bản đã biết v3 nhưng chưa biết mã 8 trở lên thì báo block hỏng, nên archive CSV, bảng mới và trọng số cần `drea` mới để giải. Block vẫn độc lập với nhau, nên song song và truy cập ngẫu nhiên vẫn còn. `-b` đổi cỡ block từ 1 tới 64 MB (mặc định 4, riêng `jpg` và `zip` là 64 để lấy trọn file): block lớn cho file nhỏ hơn, đổi lại ít việc để chia luồng và tốn RAM hơn.

## Bộ test

| Lệnh | Kiểm gì |
|---|---|
| `make test` | round-trip của mọi codec và chế độ, MP3 nhiều kiểu kể cả file hỏng, chạy 1 và 4 luồng ra cùng byte, JPEG/zip/PNG (mọi loại màu và độ sâu)/GIF (mười thói quen của bộ nén)/hồ sơ màu (nguyên, bị cắt khúc, khai sai) và 28 kiểu bảng CSV tự sinh, lành và hỏng, 68 file trọng số trong đó 26 file có header sai, nén cả hai cách, `cut` so với đúng đoạn của bản gốc, 3.120 archive bị làm hỏng |
| `make test-fuzz` | bộ giải v3 dưới ASan + UBSan với block bị phá ngẫu nhiên |
| `make test-san` | mọi test ở trên, chạy trên bản có ASan và UBSan |
| `make fuzz` | năm bộ libFuzzer: bộ giải block, bộ đọc archive, khứ hồi, lớp đóng gói JPEG/zip, và file trọng số với header bất kỳ, có và không có `-x` |
| `make bench-max` | tải corpus theo SHA-256 rồi đo |
| `make bench-max-check` | nén lại và so hash từng archive với bản đã công bố |
