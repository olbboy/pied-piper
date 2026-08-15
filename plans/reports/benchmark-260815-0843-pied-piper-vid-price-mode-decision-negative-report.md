# `vid` dùng bảng giá: thử bốn cách, cả bốn đều thua

Ngày: 2026-08-15 · 26/26 test pass · commit `42af0dc` (không đổi mã, chỉ ghi nhận)

## Kết luận trước

Chấm điểm ứng viên chế độ của `vid` bằng bảng giá range coder **thua** ước lượng entropy đang dùng, trên dữ liệu quan trọng nhất. Đã quay lại. Phát hiện được ghi vào mã nguồn và docs.

| Cách chấm điểm | LCK 1080p thật (5,21 GB) | cctv | detail | noisy | thời gian |
|---|---:|---:|---:|---:|---:|
| **Ước lượng entropy (giữ nguyên)** | **14.544x** | 246.10x | 4.36x | 1.54x | 9.6s |
| Giá trên mô hình đang chạy | 14.30x | 242.01x | 4.36x | 1.46x | , |
| Giá trên mô hình sạch, thích ứng | 14.299x | **252.08x** | 4.36x | 1.54x | 15.5s |
| Như trên, MV tính phẳng | 14.298x | 252.08x | , | , | , |
| Giá trên bản sao mô hình sống, thích ứng | 14.299x | 252.08x | 4.36x | 1.54x | , |

Cả bốn biến thể hội tụ về ~14.30x. Chỉ một ca tổng hợp (cctv, cảnh tĩnh) cải thiện 2,4%, không đủ bù 1,7% mất trên footage thật cộng 62% thời gian nén.

## Bốn giả thuyết, bốn lần sai

**1. Giá thật chuẩn hơn ước lượng.** Sai ngay lần đầu: cctv 246→242x, noisy 1.54→1.46x.

**2. Do thiên lệch trạng thái mô hình.** Giá đọc mô hình đã bị điều chỉnh bởi frame trước, nên chế độ nào giống frame trước thì được ưu ái. Sửa bằng cách tính giá từ mô hình sạch có thích ứng dọc đường. Đúng một nửa: synthetic cải thiện (cctv 252.08x) nhưng footage thật vẫn thua.

**3. Do trường vector.** 1080p có 8160 macroblock mỗi frame; tính giá chúng từ cây sạch ra ~8 bit mỗi vector trong khi cây thật thích ứng rất nhanh, nên MOTION bị định giá đắt gấp đôi. Tính phẳng phần MV: **14.298x, y hệt**. Sai.

**4. Do mất phần đã học.** Sao mô hình đang chạy rồi thích ứng dọc đường, bắt cả hai. **14.299x, y hệt.** Sai.

Bốn biến thể ra cùng một số, nghĩa là trạng thái mô hình gần như không ảnh hưởng. Khác biệt nằm ở chỗ khác: giá đi qua lưới 32 context còn ước lượng entropy là order-0 tự chứa.

## Điều rút ra

**Quyết định chế độ và quyết định parse là hai bài toán khác nhau.**

Parser của `lz` so sánh nhiều lựa chọn nhỏ (literal hay match, match dài bao nhiêu) dưới một mô hình gần như đứng yên giữa các lựa chọn đó. Ở đó giá thật đúng là thứ cần dùng, và nó đã cho +5% khi thay parse greedy.

Quyết định chế độ của `vid` so sánh nguyên frame với thống kê khác hẳn nhau. Ở đó một thước đo **tự chứa** về thống kê của chính ứng viên bền hơn bất kỳ giá nào dựa trên mô hình, vì mô hình không thể đại diện cho cả ba thống kê cùng lúc.

## Ghi chú về cách làm

Đây là lần thứ tư liên tiếp trong hai ngày mà một ước lượng "nguyên tắc hơn" thua một ước lượng thô hơn:

| Chỗ | Thay bằng | Kết quả |
|---|---|---|
| `ts` chọn stride/dod | entropy order-0 thay công thức thô | 142.7x so với 147.2x |
| `ts` cây bucket | bucket cho mọi giá trị | mất 2,5% |
| `ts` bỏ cờ zero | để zero qua cây 8 bit | mất 4% |
| `vid` chọn chế độ | giá range coder thay entropy | 14.30x so với 14.54x |

Mẫu chung: thứ trông có vẻ đúng về lý thuyết chưa chắc đúng với **cấu trúc cụ thể** của bộ mã hoá đang chạy. Đo rẻ hơn suy luận rất nhiều.

## Câu hỏi chưa giải quyết

1. cctv cải thiện 2,4% với giá thích ứng. Nội dung cảnh tĩnh là một use case docs đã nêu là thế mạnh của pp. Có đáng cho `-k vid` một cờ chọn cách chấm điểm không, hay đó là overfit vào một điểm dữ liệu?
2. Vì sao cả bốn biến thể giá ra cùng một số? Chưa truy tới cùng; nghi là lưới context làm giá của ba ứng viên dịch chuyển cùng chiều nên thứ tự không đổi.
3. Vẫn chưa có telemetry thật, và giờ cũng chưa có footage camera raw thật.
