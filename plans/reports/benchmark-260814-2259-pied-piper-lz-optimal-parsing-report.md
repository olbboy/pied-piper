# Optimal parsing cho codec `lz`

Ngày: 2026-08-14 · 23/23 test pass · `tools/pied-piper/src/codec_lz.c`, `rangecoder.h`

## Kết quả

| Corpus | Huffman (đầu ngày) | Range coder | **+ optimal parse** | gzip | zstd -3 | xz@1MB |
|---|---:|---:|---:|---:|---:|---:|
| reports-text.dat | 4.204x | 4.420x | **4.578x** | 3.121x | 3.915x | 4.931x |
| sqlite-db.dat | 4.181x | 4.643x | **4.703x** | 3.811x | 4.173x | 5.077x |
| noise-worstcase | 1.064x | 1.092x | 1.091x | 1.060x | 1.064x | 1.084x |
| zip đã mở bung | 2.85x | 3.34x | **3.45x** | - | 3.16x | 3.99x |
| heavy test 4 GB | 4.521x | - | **6.210x** | - | - | - |

Khoảng cách với `xz -6` ở cùng cửa sổ 1 MB thu từ **11% xuống 7%**.

## Thiết kế

Parse greedy chọn match dài nhất ở mỗi bước. Đường rẻ nhất qua một block thường không phải vậy: đôi khi nhận match ngắn hơn bây giờ để match tốt hơn nhiều xếp hàng ở bước sau, đôi khi nhận một literal để giữ rep-distance còn sống.

Bộ parse mới lập kế hoạch trước cửa sổ 1024 vị trí bằng quy hoạch động. Mỗi nút giữ giá rẻ nhất để đến vị trí đó, cùng độ dài, khoảng cách và rep-distance sẽ có sau bước ấy. Giá lấy từ **chính mô hình đang chạy**: range coder cho phép hỏi một bit tốn bao nhiêu, và câu trả lời là phân số, nên bảng giá mang đơn vị một phần mười sáu bit.

Điểm khiến việc này khả thi: bộ tìm match trả về các cặp (độ dài, khoảng cách) **phân biệt** thay vì mọi độ dài trung gian. Với cùng một khoảng cách thì match dài hơn luôn lợi hơn, nên các độ dài ở giữa chỉ tốn thời gian parse. Đo được: mất 1% tỷ lệ, nhanh gấp 6 lần (4.662x@4,36s xuống 4.615x@0,75s trên reports-text).

## Giá phải trả

Nén còn 4,5 MB/s mỗi block, so với 54 MB/s của greedy. Đây là đánh đổi cố hữu của optimal parsing và nằm cùng hạng với chế độ tỷ lệ cao của công cụ khác. Block vẫn chạy song song nên wall-clock trên file lớn chia theo số nhân. Bộ nhớ không đổi (104 MB ở test 4 GB).

Quét chain: 256 cho tỷ lệ tốt nhất (4.615x @4,5 MB/s), 64 cho 4.569x @6,7 MB/s, 32 cho 4.515x @8,0 MB/s. Giữ 256 vì mục tiêu vòng này là tỷ lệ.

## Chuỗi việc trong ngày

Bắt đầu từ câu hỏi nén file zip. Đo ra zip = 1.095x với mọi công cụ (đúng, vì deflate đã là entropy coder). Mở bung deflate cho thấy cơ hội thật, nhưng đồng thời phơi ra rằng codec `lz` yếu hơn xz 40% ở cùng cửa sổ. Ba vòng sửa:

| Vòng | Thay đổi | reports-text |
|---|---|---:|
| 1 | Range coder + context LZMA, rep-distance, aligned bits | 4.204x → 4.420x |
| 2 | Lazy matching | (trong vòng 1) |
| 3 | Optimal parsing bằng giá bit thật | 4.420x → 4.578x |

## Điểm yếu còn lại

7% còn lại so với xz chủ yếu là matched-literal context (literal ngay sau match được mã hóa theo byte mà match dự đoán) và mô hình literal tinh hơn (LZMA dùng cả bit vị trí). Cả hai đều nhỏ.

Cửa sổ 1 MB là ràng buộc kiến trúc của block-independent, không phải khiếm khuyết. Trên dữ liệu có dư thừa tầm rất xa, cửa sổ lớn đáng thêm 18% (đo: xz 1MB 3.99x lên 64MB 4.70x).

Chưa làm: transcode bitstream deflate để nén thật file zip. Đo được 240 luồng trong 3 archive thật thì zlib chuẩn chỉ tái tạo lại được 2, nên cách dò level không dùng được; phải transcode chính bitstream, là một hệ con lớn.

## Câu hỏi chưa giải quyết

1. Optimal parsing đang là mặc định. Có nên thêm cờ chọn mức (greedy nhanh / DP chậm) không, hay giữ một chế độ cho đơn giản?
2. Transcode deflate có làm không? Đó là việc duy nhất còn lại để trả lời trực tiếp "nén file zip".
3. Codec `ts` vẫn chưa có dữ liệu telemetry thật nào để đo.
