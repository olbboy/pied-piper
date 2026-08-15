# Transcode deflate: làm xong, đo xong, và con đường bị chặn

Ngày: 2026-08-14 · 23/23 test pass · `tools/pied-piper/bench/deflate-transcode/`

## Kết luận trước

Transcode deflate **hoạt động và chính xác tuyệt đối** (243/243 luồng tái tạo khớp từng byte trên archive thật), nhưng **chỉ đáng 1,010x**. Không đủ để trả lời câu "nén file zip". Con đường bị chặn vì lý do toán học, không phải vì thiếu công sức.

Đã commit mã đo làm bằng chứng, không link vào `pp`.

## Cơ hội có thật

| | Kích thước |
|---|---:|
| zip gốc (archive docx) | 7.466.426 B |
| giải bung hoàn toàn | 20.366.055 B |
| nén lại bằng `xz -9` cửa sổ 64 MB | 4.330.232 B |

Tức **1,72x** so với 1,018x khi nén thẳng. Cơ hội không phải tưởng tượng.

## Nhưng chỉ có hai cách giữ lossless, và cả hai đều tắc

### Cách 1: tái tạo bộ encode

Lưu "zlib level 6" rồi chạy lại. Thử **mọi level 1-9 nhân mọi strategy** của zlib trên 240 luồng thuộc ba archive thật:

**Tái tạo được 2.**

File thật do những bộ deflate khác zlib sinh ra (Google Drive, Java, các tool đóng gói riêng). Cách này chết trên dữ liệu thật.

### Cách 2: transcode bitstream

Giữ nguyên parse của deflate, chỉ thay tầng entropy. Đúng theo cấu tạo. Đã viết xong và **hoạt động**:

| Archive | Luồng | Tái tạo đúng | Token |
|---|---:|---:|---:|
| 210726.zip (701 MB) | 171 | **100%** | 449.058.815 |
| 工商业储能案例.zip (135 MB) | 53 | **100%** | 75.668.956 |
| System prompt chatbot (7,5 MB) | 19 | **100%** | 5.328 |

Bộ parse xử lý được cả archive dùng data descriptor (local header ghi `csize=0`, phải đọc central directory), cả hai cách mã hoá độ dài 258 (symbol 285 và symbol 284 với extra 31), block stored/fixed/dynamic, và bit đệm cuối.

**Nhưng lợi ích chỉ 1,010x.** Đo entropy trên 590.499 token thật của một zip chứa mã nguồn và text, mô hình hoá đúng cách một range coder tốt sẽ làm (cờ match theo trạng thái trước, literal theo byte trước, symbol length và distance, extra bit nguyên vẹn):

| | Bit |
|---|---:|
| deflate gốc | 1.029.604 B |
| entropy của token với context | 1.015.600 B |

Lý do: bảng Huffman của deflate **vốn đã khớp riêng cho từng block**. Nó đã gần entropy order-0 rồi. Thêm context chỉ vét được 1%.

## Vì sao hai cách đó là tất cả

Muốn lấy 1,72x thì phải lưu **cả hai**:
- token để tái tạo deflate: 7,4 MB (transcode chỉ giảm được 1%)
- nội dung đã nén lại: 4,3 MB

Tổng 11,7 MB, lớn hơn chính archive 7,4 MB. Trừ khi token được **suy ra** thay vì lưu, tức tái tạo bộ encode, mà cách đó đã đo là 2/240.

## Một phần của 1,72x thậm chí không liên quan deflate

| Nén lại nội dung đã bung (20,4 MB) | Kết quả |
|---|---:|
| `xz -9` cửa sổ 64 MB | 4.330.232 B |
| `xz -9` cửa sổ 1 MB | 5.106.225 B |
| `pp -k lz` (block 1 MB) | 5.908.378 B |

Cửa sổ lớn một mình đáng **1,18x**. Đó là cái giá của tính độc lập block, thứ mua lại được throughput song song và random-access decode. Không phải khiếm khuyết cần sửa.

## Đo sai giữa chừng, và cách phát hiện

Lần dump token đầu tiên cho kết quả **0,915x**, tức nở ra. Nguyên nhân không phải kỹ thuật mà là harness: tôi ghi 6 byte thô cho mỗi match token, trong khi deflate đóng gói chúng trong vài bit. Phải đo bằng entropy có mô hình mới ra con số thật là 1,010x.

Bài học ghi lại: khi đo tiềm năng của một biểu diễn, phải đo **entropy của biểu diễn đó**, không phải kích thước một cách dump tuỳ tiện.

## Trạng thái mã

`bench/deflate-transcode/` chứa `deflate.h`, `deflate_tokens.h` (parse + rebuild), cùng ba chương trình đo: `verify-roundtrip.c`, `dump-tokens.c`, `block-stats.c`. Build độc lập, không link vào `pp`. 23/23 test của `pp` vẫn pass.

## Câu hỏi chưa giải quyết

1. Có nên bỏ hẳn thư mục thí nghiệm này không, hay giữ làm bằng chứng để khỏi ai làm lại? Tôi giữ vì lý do thứ hai.
2. Cửa sổ 1 MB đáng 1,18x nếu nới. Có nên cho chọn block size lớn hơn qua tham số (đổi RAM và song song lấy tỷ lệ) không?
3. Codec `ts` vẫn chưa có dữ liệu telemetry thật nào để đo, và đó là mục tiêu ban đầu của cả dự án.
