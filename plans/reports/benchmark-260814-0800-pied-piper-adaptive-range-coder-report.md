# Range coder thích ứng cho codec `vid`

Ngày: 2026-08-14 · 23/23 test pass · `tools/pied-piper/src/rangecoder.h`, `codec_vid.c`

## Kết quả

Footage thật, 30 giây gameplay LCK 1080p60 giải ra raw (5,21 GB):

| Công cụ | Kết quả | Tỷ lệ | Thời gian |
|---|---:|---:|---:|
| x264 -qp 0 | 204.489.322 B | 27.36x | 6.3s |
| **pp -k vid** | **396.503.501 B** | **14.11x** | 10.6s |
| FFV1 -level 3 | 774.771.832 B | 7.22x | 3.5s |
| zstd -3 -T18 | 1.629.567.277 B | 3.43x | 1.0s |

13.53x → **14.11x** (+4,3%), tức **vượt FFV1 95%**. x264 còn hơn 1,9 lần.

Corpus tổng hợp 640×480:

| Nội dung | Huffman | **Range coder** | FFV1 | x264 -qp 0 |
|---|---:|---:|---:|---:|
| Chi tiết ảnh chụp | 3.98x | **4.15x** | 3.64x | 5.32x |
| Cảnh tĩnh | 234.34x | 246.10x | 126.10x | 320.96x |
| Nhiễu cảm biến | 1.50x | 1.49x | 1.54x | 1.53x |

## Thiết kế

Range coder nhị phân kiểu LZMA, xác suất 11 bit, cập nhật bằng cách dịch một phần năm khoảng cách về phía kết quả quan sát. Ký hiệu mã hóa qua cây bit; bit đẳng xác suất (phần extra của run và của vector) đi thẳng không mô hình.

Hai lý do thay canonical Huffman. Một ký hiệu Huffman tốn tối thiểu một bit trọn vẹn, mà trên video đã dự đoán thì phân bố nhọn đến mức sàn đó là tổn thất chính. Và mô hình thích ứng không cần truyền bảng nào cả, trong khi bảng độ dài mã trước đây tốn vài trăm byte mỗi block.

Mô hình được reset ở đầu mỗi block, nên tính độc lập của block và tính chất middle-out không đổi.

## Điều bất ngờ: range coder tự nó chỉ cho +3,3%

Đó là ít hơn kỳ vọng. Phần lớn giá trị nằm ở chỗ khác: **context trở nên gần như miễn phí**.

Với Huffman, mỗi context là một bảng phải truyền, nên số context hữu ích bị chặn ở 8. Với mô hình thích ứng thì chi phí duy nhất là bộ nhớ và độ loãng thống kê. Nâng lưới lên 32 context (16 mức hoạt độ × luma/chroma) cho thêm 1%:

| Cấu hình | Tỷ lệ |
|---|---:|
| Huffman, 8 context | 13.525x |
| Range coder, 8 context | 13.965x |
| Range coder, 32 context | **14.112x** |

## Hai thứ đã thử và không hiệu quả

**96 context** (thêm chiều chế độ frame): 14.105x, tệ hơn 32 context. Quá nhiều context làm loãng thống kê, mỗi cái thích ứng chậm hơn.

**Zigzag residual** trước khi vào cây bit: 14.095x, tệ hơn 0,1%. Lý luận ban đầu của tôi là cây 8 bit sẽ tách 0-127 khỏi 128-255 tức cắt đôi đỉnh phân bố. Nhưng mỗi nút của cây thích ứng tự học ngưỡng của nó, nên thứ tự ký hiệu không quan trọng như với Huffman. Đã bỏ, giữ zigzag cho vector chuyển động nơi nó vốn có sẵn.

Cả hai đều ghi lại trong comment mã nguồn để khỏi ai làm lại.

## Chi phí

Thời gian nén 9,2s → 10,6s trên 5,21 GB (+15%). Giải nén 2.905 ms, 1.926 MB/s. RSS 466 MB, không đổi.

## Điểm yếu còn lại

Bù chuyển động hiện chỉ nguyên pixel, một vector một block, một frame tham chiếu. x264 có nửa và một phần tư pixel, chia block nhỏ hơn, nhiều frame tham chiếu, cùng dự đoán intra nhiều hướng. Đó là toàn bộ khoảng cách 1,9 lần còn lại, và nó là khoảng cách kiến trúc chứ không phải khoảng cách entropy coding nữa.

Mọi số video vẫn đo trên nguồn đã qua nén lossy rồi giải ra.

## Câu hỏi chưa giải quyết

1. Bù chuyển động nửa pixel là bước tiếp theo có giá trị nhất, thường cho 5 đến 10%. Có làm không?
2. Còn nên đầu tư thêm vào video, hay quay lại codec `ts` (telemetry) vốn là mục tiêu ban đầu và vẫn chưa có dữ liệu thật để đo?
