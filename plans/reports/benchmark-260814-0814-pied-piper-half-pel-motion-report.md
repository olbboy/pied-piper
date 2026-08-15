# Bù chuyển động nửa pixel cho codec `vid`

Ngày: 2026-08-14 · 23/23 test pass · `tools/pied-piper/src/codec_vid.c`

## Kết quả

Footage thật, 30 giây gameplay LCK 1080p60 giải ra raw (5,21 GB):

| Công cụ | Kết quả | Tỷ lệ | Thời gian |
|---|---:|---:|---:|
| x264 -qp 0 | 204.489.322 B | 27.36x | 6.3s |
| **pp -k vid** | **384.733.106 B** | **14.54x** | 9.6s |
| FFV1 -level 3 | 774.771.832 B | 7.22x | 3.5s |

14.11x → **14.54x** (+3,1%), tức **vượt FFV1 101%**, và **nhanh hơn** bản nguyên pixel (10,6s xuống 9,6s). Residual nhỏ hơn nghĩa là ít ký hiệu phải range-code hơn, bù thừa chi phí nội suy.

Corpus tổng hợp 640×480:

| Nội dung | Nguyên pixel | **Nửa pixel** | FFV1 | x264 -qp 0 |
|---|---:|---:|---:|---:|
| Chi tiết ảnh chụp | 4.15x | **4.36x** | 3.64x | 5.32x |
| Chi tiết + nhiễu cảm biến | 1.49x | **1.54x** | 1.54x | 1.53x |
| Cảnh tĩnh | 246.10x | 246.10x | 126.10x | 320.96x |

Trên nhiễu cảm biến, pp giờ **ngang FFV1 và vượt nhẹ x264**. Trên ảnh chụp vượt FFV1 20%. Cảnh tĩnh không đổi vì không có chuyển động để bù.

## Thiết kế

Vector lưu ở đơn vị nửa pixel; ±16 pixel thành ±32, vẫn thừa chỗ trong int8. Tìm nguyên pixel trước bằng log search cũ, rồi quét tám vị trí nửa pixel quanh kết quả.

Nội suy bilinear với làm tròn số nguyên cố định: `(a+b+1)>>1` cho vị trí nửa theo một trục, `(a+b+c+d+2)>>2` cho vị trí chéo. Cả hai đầu đi qua đúng một hàm nên không thể lệch nhau.

Tách vector thành gốc nguyên pixel và pha được làm trong `mv_split`, có kẹp biên để mọi lần đọc kể cả pixel +1 mà pha cần đều nằm trong plane. Encoder và decoder cùng gọi hàm đó nên một lần kẹp không bao giờ làm hai bên lệch pha.

Chroma thừa hưởng vector luma chia theo hệ số subsample, và vì cả hai đều ở đơn vị nửa pixel của chính mình nên 4:2:0 giữ được độ chính xác tương đương thay vì mất một nửa.

## Bộ lọc 6-tap: thử và bỏ

Bộ lọc `(1, -5, 20, 20, -5, 1)/32` kiểu H.264 cho **14.516x so với 14.544x** của bilinear, đồng thời chậm hơn 17%.

Lý do: bilinear làm mượt, mà bộ encode lossy sinh ra chính các frame này cũng đã làm mượt sẵn ở 4,33 Mbps. Bộ lọc sắc hơn đi ngược đặc tính dữ liệu. Tầm với rộng của nó (2 pixel lùi, 3 tiến) còn buộc thu hẹp vùng vector dùng được ở rìa khung hình.

Trên footage camera raw thật, chưa từng qua encoder, cán cân có thể ngược lại. Đã ghi vào comment mã nguồn kèm số đo để ai đó có dữ liệu raw thật sẽ thử lại đúng chỗ.

## Vị trí hiện tại so với khởi điểm

| Mốc | Footage thật | So với FFV1 |
|---|---:|---:|
| Huffman, chỉ spatial + temporal | 11.64x | +61% |
| Thêm bù chuyển động nguyên pixel | 13.53x | +87% |
| Range coder + 32 context | 14.11x | +95% |
| **Nửa pixel** | **14.54x** | **+101%** |

x264 -qp 0 vẫn hơn 1,88 lần.

## Điểm yếu còn lại

Khoảng cách với x264 giờ nằm ở chia block biến thiên (x264 dùng từ 16×16 xuống 4×4), nhiều frame tham chiếu, dự đoán intra nhiều hướng, và một phần tư pixel. Đó là bốn hạng mục kiến trúc, mỗi cái đáng vài phần trăm.

Mọi số video vẫn đo trên nguồn đã qua nén lossy rồi giải ra.

## Câu hỏi chưa giải quyết

1. Bốn hạng mục còn lại đều nhỏ dần. Có tiếp không, hay dừng ở mốc gấp đôi FFV1?
2. Codec `ts` (telemetry) vốn là mục tiêu ban đầu và vẫn chưa có dữ liệu thật nào để đo.
