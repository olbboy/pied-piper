# Test trên video thật: LCK 2026 highlights, 1080p60 H.264

Ngày: 2026-08-13 · Nguồn: `FULL HIGHLIGHTS KT vs DK MATCH 22 LCK 2026 (1080p, h264).mp4`, 678 MB, 21m53s, 4.33 Mbps, yuv420p

## Test 1: nén thẳng file MP4 (678 MB, toàn bộ)

| Công cụ | Kết quả | Tỷ lệ | Thời gian |
|---|---:|---:|---:|
| **pp -k lz** | 710.190.080 B | **1.001x** | 5.1s @ 138 MB/s |
| xz -1 | 710.138.332 B | 1.0009x | 11s |
| gzip -6 | 710.241.384 B | 1.0008x | 9s |
| zstd -3 | 710.428.284 B | 1.0005x | <1s |

Không công cụ nào nén được, chênh lệch giữa chúng dưới 0,05%. Đây là kết quả đúng: H.264 đã là đầu ra của entropy coder. Round-trip khớp từng bit, RSS 178 MB trên file 678 MB.

Đây chính là chỗ Pied Piper trong phim gian lận. Demo "132GB → 24GB video 3D" chỉ có nghĩa nếu input chưa nén, và phim không bao giờ nói điều đó.

## Test 2: video RAW 1080p, đoạn 30 giây (5,21 GB)

Giải 30 giây gameplay ra Y4M: 1799 frame 1920×1080 yuv420p, 5.595.620.482 byte.

| Công cụ | Kết quả | Tỷ lệ | Thời gian |
|---|---:|---:|---:|
| x264 -qp 0 | 204.489.322 B | **27.36x** | 6.3s |
| **pp -k vid** | **480.934.731 B** | **11.64x** | **6.5s** |
| FFV1 -level 3 | 774.771.832 B | 7.22x | 3.5s |
| zstd -3 -T18 | 1.629.567.277 B | 3.43x | 1.0s |

**pp vượt FFV1 61%** ở cùng mức thời gian. x264 -qp 0 vẫn hơn pp 2,4 lần, khoảng cách đúng như đã đo trên corpus tổng hợp: nó có bù chuyển động, pp chỉ dự đoán từ pixel láng giềng và frame trước.

Round-trip khớp từng bit, CRC verified. Giải nén 2.780 MB/s. RSS 451 MB trên file 5,21 GB.

## Cảnh báo quan trọng về con số 11,64x

Nguồn là video **đã qua nén lossy** rồi giải ra. Bộ encode H.264 ở 4,33 Mbps đã lượng tử hóa và xóa phần lớn nhiễu tần số cao, nên các frame giải ra mượt và dễ dự đoán hơn nhiều so với raw camera thật. Tỷ lệ 11,64x được thổi lên vì lý do đó.

Đối chiếu: trên corpus tổng hợp có nhiễu cảm biến, pp chỉ đạt **1,48x**. Đó mới là bậc độ lớn cho footage camera chưa qua nén.

Cũng cần nói rõ: nén lossless đoạn 30 giây này cho ra **459 MB**, trong khi chính đoạn đó ở dạng H.264 gốc chỉ **11,0 MB**. Lossless lớn hơn **41,6 lần**. Nén lossless không phải để thay thế phân phối video, mà để lưu trữ và làm trung gian trong pipeline sản xuất, nơi không được phép mất một bit nào.

## Bug thật do file này phát hiện

Lần chạy đầu ra `blocks=1799` với đúng 1799 frame, tức **mỗi block chỉ chứa một frame**. Chế độ temporal cần frame trước trong cùng block nên nó bị vô hiệu hóa hoàn toàn. Nguyên nhân: `VID_BLOCK_TARGET` đặt 2 MB trong khi một frame 1080p yuv420p là 3,1 MB, nên phép chia luôn ra 0 rồi bị kẹp về 1. Ở 640×480 (460 KB/frame) lỗi này không bộc lộ vì vẫn được 4 frame mỗi block. Chỉ có video thật độ phân giải thật mới lộ ra.

Quét lại tham số:

| Frame mỗi block | Tỷ lệ | Thời gian | RSS |
|---:|---:|---:|---:|
| 1 | 6.787x | 7,5s | 414 MB |
| 2 | 8.857x | 44s | 868 MB |
| 5 | 10.748x | 87s | 2.055 MB |
| 10 | **11.635x** | 86s | 4.005 MB |

Ratio tăng mạnh nhưng thời gian và RAM nổ theo. Truy nguyên: ứng viên `lz` chạy trên block lớn. Đo lại khi tắt hẳn ứng viên đó cho kết quả **giống hệt về kích thước** (chênh 0,005%) nhưng nhanh hơn 28 lần và tốn RAM ít hơn 3 lần. Nói cách khác, chế độ temporal đã thay thế hoàn toàn vai trò của `lz` trên video nhiều frame.

Ba thay đổi:

Kích thước block tính theo **số frame** (mặc định 10) chứ không theo byte, nên độ phân giải không còn làm hỏng GOP. Ngân sách RAM cho wave giới hạn ở 768 MB, và khi vượt thì **giảm số block chạy song song** chứ không rút ngắn GOP, vì throughput là thứ rẻ hơn để đánh đổi. Bộ đệm `lz` chỉ được cấp khi block đúng một frame, tức khi temporal không khả dụng, và ngưỡng kích hoạt siết từ 1/8 xuống 1/64.

Kết quả sau sửa: **11.635x, 6,5s, RSS 451 MB**. So với trước: ratio gấp 1,71 lần, thời gian bằng 1/13, RAM bằng 1/9.

## Trạng thái

23/23 test pass sau thay đổi. Test 4 GB vẫn giữ RSS dưới trần.

## Câu hỏi chưa giải quyết

1. GOP 10 frame là mặc định chọn theo đo đạc trên clip này. Có nên cho chỉnh qua tham số dòng lệnh không, vì nội dung tĩnh hơn sẽ hưởng lợi từ GOP dài hơn?
2. Mọi số video tới giờ đều đo trên nguồn đã qua nén lossy rồi giải ra. Muốn biết pp làm được gì trên raw thật thì cần footage chưa từng qua encoder.
3. Ngân sách RAM 768 MB là chọn tay. Có nên đọc RAM khả dụng của máy thay vì hằng số không?
4. x264 -qp 0 hơn 2,4 lần nhờ bù chuyển động. Có đáng thêm bù chuyển động dạng đơn giản (khớp block giữa hai frame) vào codec `vid` không, hay chấp nhận vị trí hiện tại?
