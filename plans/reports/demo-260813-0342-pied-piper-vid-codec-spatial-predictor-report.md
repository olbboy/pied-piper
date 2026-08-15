# Báo cáo vòng 3: codec `vid` với spatial predictor

Ngày: 2026-08-13 · Trạng thái: **hoàn thành, 23/23 test pass** · Mã nguồn `tools/pied-piper/src/codec_vid.{h,c}` · Docs `docs/pied-piper-compressor.md`

## Vị trí đạt được so với codec video chuyên dụng

640×480 yuv420p, 5 giây, máy 18 nhân:

| Nội dung | pp -k vid | pp -k lz (vòng trước) | FFV1 | x264 -qp 0 |
|---|---:|---:|---:|---:|
| Cảnh tĩnh | **319.10x** @0.14s | 294.95x | 126.10x @0.07s | 320.96x @0.07s |
| Chi tiết ảnh chụp | **3.23x** @0.11s | 2.58x | 3.64x @0.20s | 5.32x @0.31s |
| Nhiễu cảm biến | **1.48x** @0.12s | 1.31x | 1.54x @0.21s | 1.53x @0.70s |

Kết luận trung thực: ngang x264 và hơn FFV1 2.5 lần trên cảnh tĩnh; thua FFV1 10% trên ảnh chụp và 4% trên nhiễu nhưng nhanh hơn gần gấp đôi. Khoảng cách với vòng trước thu hẹp từ 29% và 15% xuống còn 10% và 4%.

## Thiết kế

Mỗi frame chọn một trong hai chế độ theo bit cost đo được. SPATIAL dùng predictor MED của JPEG-LS và FFV1. TEMPORAL lấy sai phân với frame trước **trong cùng block**, không vượt ranh giới block nên tính độc lập của block được giữ nguyên, tức middle-out vẫn đúng.

Residual mã hóa qua 8 context, mỗi context một bảng Huffman. Context tính từ hai residual láng giềng đã mã hóa, không phải từ pixel. Đo trên chi tiết dày: không context 2.20 bit/pixel, context từ pixel 1.55, context từ residual 1.58. Chênh 0.03 bit là giá rẻ để decoder chọn bảng chỉ từ dữ liệu đã giải mã, không phải đan xen dựng lại pixel.

Zero-run cần thiết vì một ký hiệu Huffman tốn tối thiểu 1 bit; không có nó, một frame tĩnh vẫn tốn 57 KB dù rỗng.

Mỗi block còn được nén thử bằng `lz` và bên nhỏ hơn thắng, ghi trong byte type. Vì block vốn độc lập, lựa chọn làm được theo từng block mà không tốn gì lúc giải nén.

## Bốn iteration, mỗi vòng do đo đạc dẫn

| # | Đo được | Hành động | Kết quả |
|---|---|---|---|
| 1 | Predictor MED cho residual 2.02 bit/pixel trong khi LZ tốn 3.83 | Viết codec vid với MED + temporal + zero-run | detail 2.58x → 2.81x |
| 2 | Entropy có context chỉ 1.55 bit so với 2.20 không context | Thêm 8 context, mỗi context một bảng | detail 2.81x → 3.24x |
| 3 | Chi phí bảng 1184 byte/block giết file nhỏ và nội dung phẳng | Mã bảng thưa (1 bit hiện diện + 4 bit) và cho encoder tự chọn có dùng context không | smptebars 912x → 1514x, tiny 11.9x → 22.7x |
| 4 | vid và lz thắng ở hai loại nội dung trái ngược | Mỗi block đua cả hai, giữ bên nhỏ hơn | cảnh tĩnh 319x, cao hơn cả hai codec chạy riêng |

Sau vòng 4, encode chậm vì chạy hai codec mọi block (detail 1.36s, noisy 2.62s). Thêm điều kiện chỉ thử `lz` khi bản dự đoán đã nhỏ hơn 1/8 đầu vào: nhanh hơn 11 đến 22 lần, ratio giảm dưới 1%.

## Bug thật đã bắt

Khi thêm meta section vào container, bước ghi lại bảng size sau `fseek` bị rơi mất. Nén báo thành công, giải nén hỏng toàn bộ với `inlen=0`. Instrument decoder rồi lần ra trong một lượt. Bài học: bảng placeholder phải được patch ở offset tính từ `HDR_SIZE + 4 + meta_len`, không phải ngay sau header.

## Mở rộng đầu vào

Y4M tự mô tả nên chỉ cần `pp c -k vid in.y4m out.pp`. Video raw không header, dạng cảm biến và card capture xuất ra, dùng `-g 1920x1080` hoặc `-g 640x480:422`. Hỗ trợ 420, 422, 444, mono, tất cả đều có test round-trip.

Header Y4M và các marker `FRAME\n` lưu trong meta section rồi tái tạo lúc giải nén nên không tốn byte nào mỗi frame. Marker có tham số thì codec từ chối và nói rõ thay vì đoán.

## Kiểm chứng

23/23 test pass gồm mọi chroma format, raw không header, từ chối input không phải video, quét corruption toàn bộ vị trí byte. Test 4GB giữ RSS dưới 500MB. Clean rebuild không warning với `-Wall -Wextra`.

## Điểm yếu còn lại

Huffman chặn dưới ở 1 bit mỗi ký hiệu và không mã hóa được phân số bit. Đây là phần lớn khoảng cách còn lại với FFV1, vốn dùng range coder. Đó là việc tiếp theo nếu muốn bám sát FFV1 trên ảnh chụp.

x264 -qp 0 vẫn hơn hẳn trên chi tiết (5.32x so với 3.23x) vì nó có bù chuyển động và biến đổi, không chỉ dự đoán pixel láng giềng. Không có ý định đuổi theo hướng đó.

Corpus vẫn là video tổng hợp từ ffmpeg. Chưa đo trên footage camera thật.

## Chạy lại

```bash
cd tools/pied-piper && make demo-video
```

## Câu hỏi chưa giải quyết

1. Có làm range coder thay Huffman cho `vid` không? Đó là bước duy nhất còn lại để bám sát FFV1 trên ảnh chụp, nhưng sẽ chậm hơn và phức tạp hơn đáng kể.
2. Footage camera thật để thay corpus tổng hợp, cùng câu hỏi với telemetry ở vòng trước.
3. Có mở rộng `vid` sang ảnh tĩnh (PNG/BMP sequence, ảnh machine-vision) không? Cùng một predictor, chỉ khác container.
4. Fuzzing vẫn chưa chạy, giờ có thêm bề mặt tấn công là parser Y4M và meta section.
