# grid-freq: truy nguyên 2% cuối cùng

Ngày: 2026-08-15 · 26/26 test pass · `tools/pied-piper/src/codec_ts.{h,c}`, `rangecoder.h`

## Kết quả

`grid-freq` **19.872x → 20.363x**, vượt bản Huffman (20.293x). Đây là corpus cuối cùng còn thua nó.

| Corpus | pp | Huffman | gzip | zstd -3 |
|---|---:|---:|---:|---:|
| sensor-resting | **2034.07x** | , | 545.55x | 867.40x |
| battery-soc | **150.25x** | 60.44x | 27.87x | 33.27x |
| grid-freq | **20.36x** | 20.29x | 9.95x | 7.61x |
| historian-timestamped | **20.27x** | , | 4.62x | 4.40x |
| scada-interleaved | **17.42x** | , | 5.86x | 6.06x |
| sensor-nan-gaps | **13.68x** | , | 5.25x | 5.30x |
| pv-power | **10.38x** | 10.02x | 4.90x | 4.39x |
| noise-worstcase | **1.14x** | 1.10x | 1.06x | 1.06x |

## Hai giả thuyết sai trước khi đo đúng

**Giả thuyết 1: thiếu context.** Dữ liệu là AR(1) hồi quy về trung bình, nên tôi đoán delta liên tiếp tương quan âm và context hiện tại đã vứt mất dấu. Đo entropy có điều kiện: order-0 là 3.0836 bit, thêm độ lớn còn 3.0834, thêm cả dấu còn 3.0828. **Đáng 0,02%.** Sai.

**Giả thuyết 2: tốc độ thích ứng.** Tôi tính phương sai của bộ ước lượng ở `RC_MOVE_BITS=5` và thấy nó khớp với khoảng trống. Quét 4, 5, 6, 7 trên năm corpus: **5 đã là tối ưu cho tất cả.** Sai.

## Đo thẳng thì ra ngay

Gắn đo giá từng thành phần trong encoder:

| | bit/mẫu |
|---|---:|
| entropy order-0 của residual | 3.084 |
| cờ zero thực chi | 0.722 (lý tưởng 0.710) |
| cây ký hiệu thực chi | 2.496 (lý tưởng 2.374) |
| tổng mô hình | 3.218 |
| thực tế xuất ra | 3.220 |

Cờ zero chỉ dư 1,7%. **Cây ký hiệu dư 5%.** Nguyên nhân là độ sâu: mỗi trong tám tầng mang sai số ước lượng riêng, và chúng cộng dồn dọc đường đi.

Giá trị nhỏ nay đi qua cây 4 tầng, chỉ thoát sang cây rộng khi buộc phải. Quét độ rộng 3 đến 6 bit cho thấy 4 là điểm cân bằng, chênh lệch giữa các lựa chọn dưới 1%.

## Một cái bẫy tìm thấy dọc đường

Lần đầu gắn đo, tổng mô hình ra 3.137 trong khi thực tế xuất ra 3.220. Chênh 2,6% không giải thích được. Không phải escape (đếm được: 0 lần), không phải header (nhẩm ra 0,001 bit/mẫu).

Thay bảng giá bằng `log2` chính xác thì tổng thành 3.218, khớp với 3.220. Nghĩa là **bảng giá của range coder đọc thấp 2,6%**, vì logarit dốc đúng ở vùng mà một mô hình đã thích ứng dành phần lớn thời gian.

Bảng nay đánh chỉ số mịn gấp bốn. Nó **không đổi kết quả** của optimal parser trong `lz` (parser chỉ so sánh giá với nhau nên thiên lệch hệ thống triệt tiêu), nhưng một hàm giá sai là cái bẫy ngầm cho bất kỳ ai mở rộng parser sau này.

## Trạng thái

26/26 test pass, test 4 GB giữ RSS dưới trần. `ts` giờ vượt bản Huffman trên mọi corpus.

## Câu hỏi chưa giải quyết

1. Vẫn chưa có telemetry thật. Mọi thứ ở trên đo trên dữ liệu tôi tự sinh.
2. `pv-power` và `scada-interleaved` tụt nhẹ (0,6% và 1,1%) khi cây ngắn lại, vì giá trị lớn phải đi 4+8 tầng. Có thể chọn độ rộng cây theo block và báo bằng 2 bit header, nhưng lợi ích dưới 1%.
3. Ba codec giờ đều dùng chung range coder. Bảng giá mới có thể dùng để chọn mode trong `vid` thay cho ước lượng entropy hiện tại, chưa thử.
