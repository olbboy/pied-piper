# Bù chuyển động cho codec `vid`

Ngày: 2026-08-13 · 23/23 test pass · `tools/pied-piper/src/codec_vid.c`

## Trả lời câu hỏi "thuật toán có khả thi không"

Không, kết luận đó sai. Trước khi thêm bù chuyển động, pp đã vượt FFV1 61% trên footage 1080p thật. FFV1 là codec lossless chuẩn của FFmpeg, dùng trong lưu trữ phim và truyền hình, đó là đối thủ thật chứ không phải một baseline yếu. Thứ pp thiếu là bù chuyển động, và đó là lý do x264 dẫn trước, không phải vì cách tiếp cận sai.

## Kết quả sau khi thêm

Footage thật, 30 giây gameplay LCK 1080p60 giải ra raw (5,21 GB):

| Công cụ | Kết quả | Tỷ lệ | Thời gian |
|---|---:|---:|---:|
| x264 -qp 0 | 204.489.322 B | 27.36x | 6.3s |
| **pp -k vid** | **413.722.822 B** | **13.53x** | 9.2s |
| FFV1 -level 3 | 774.771.832 B | 7.22x | 3.5s |
| zstd -3 -T18 | 1.629.567.277 B | 3.43x | 1.0s |

11.64x → **13.53x**, tức **vượt FFV1 87%**. x264 còn hơn 2 lần.

Corpus tổng hợp 640×480:

| Nội dung | pp trước MC | **pp sau MC** | FFV1 | x264 -qp 0 |
|---|---:|---:|---:|---:|
| Chi tiết ảnh chụp | 3.23x | **3.98x** | 3.64x | 5.32x |
| Nhiễu cảm biến | 1.48x | 1.50x | 1.54x | 1.53x |
| Cảnh tĩnh | 319.10x | 234.34x | 126.10x | 320.96x |

Trên ảnh chụp pp **vượt FFV1** lần đầu (3.98x so với 3.64x) và chạy nhanh gần gấp đôi.

## Thiết kế

Mỗi macroblock 16×16 luma tìm vector riêng trong frame trước **cùng block**, nên tính độc lập của block không đổi. Tầm tìm ±16 pixel, log search khởi từ vector zero và vector của block trái và trên, tinh chỉnh bằng cross thu nhỏ 8→4→2→1, SAD có thoát sớm.

Vector mã hóa bằng hiệu với block trái, zigzag, qua một bảng Huffman 256 ký hiệu dùng chung. Block cạnh nhau di chuyển cùng hướng nên hiệu dồn về 0. Chroma dùng chung vector, chia đôi trên trục bị subsample.

MOTION là chế độ thứ ba bên cạnh SPATIAL và TEMPORAL, chọn theo chi phí đo được. Trường mode mở rộng từ 1 lên 2 bit mỗi frame.

## Hai điều phải sửa trong quá trình

**Hàm ước lượng chi phí sai.** Bản đầu dùng tổng độ lớn residual để chọn chế độ. Nó chọn MOTION trên nội dung phẳng và gradient, nơi kết quả mã hóa thực tế lại tệ hơn (gradient tụt từ 22.8x xuống 13.8x). Nguyên nhân: tổng độ lớn bỏ qua zero-run và bỏ qua mức độ dồn của phân bố. Thay bằng ước lượng entropy order-0 của các literal cộng chi phí run, tức mô phỏng đúng thứ bộ mã hóa thật sự làm.

**Quét tham số.** MB=16 với tầm ±16 là điểm cân bằng: MB=8 chậm hơn 14% mà không hơn tỷ lệ (13.501x so với 13.525x), tầm ±32 chỉ thêm 0,2%.

## Đánh đổi đã chấp nhận

Cảnh tĩnh tụt từ 319.10x xuống 234.34x. Nguyên nhân không phải MC mà là quyết định ở vòng trước: ứng viên `lz` chỉ được cấp bộ đệm khi block chứa đúng một frame, vì trên video nhiều frame nó ngốn 28 lần thời gian và 3 lần RAM để đổi lấy 0,005%. Trên nội dung tổng hợp cực phẳng thì `lz` vẫn thắng (vệt màu 2030x so với 1672x). Docs nói rõ điều này và khuyên thử cả hai khi nội dung là màn hình tĩnh hoặc render.

## Điểm yếu còn lại

Huffman chặn dưới ở 1 bit mỗi ký hiệu và không mã hóa được phân số bit; x264 dùng CABAC. Đó là khoảng cách lớn nhất còn lại.

Bù chuyển động hiện chỉ nguyên pixel, một vector một block, một frame tham chiếu. x264 có nửa và một phần tư pixel, chia block nhỏ hơn, nhiều frame tham chiếu.

Mọi số video vẫn đo trên nguồn đã qua nén lossy rồi giải ra, nên bị thổi lên so với raw chưa từng qua encoder.

## Câu hỏi chưa giải quyết

1. Có làm range coder thay Huffman không? Đó là bước đơn lẻ có tác động lớn nhất còn lại, nhưng chậm hơn và phức tạp hơn nhiều.
2. Bù chuyển động nửa pixel có đáng không? Thường cho 5 đến 10% trên footage thật, đổi lại phải nội suy.
3. Có nên cho `-k vid` tự thử `-k lz` ở mức toàn file (nén hai lần, giữ bên nhỏ) để khỏi bắt người dùng tự chọn không?
