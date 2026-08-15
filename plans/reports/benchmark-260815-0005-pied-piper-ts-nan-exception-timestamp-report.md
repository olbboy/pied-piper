# Codec `ts`: luồng ngoại lệ cho NaN, và cột timestamp

Ngày: 2026-08-15 · 26/26 test pass · `tools/pied-piper/src/codec_ts.{h,c}`

## Đo trước, sửa sau, và một dự đoán sai

Tôi dựng bốn ca rồi đo hiện trạng trước khi động vào mã. Kết quả bác bỏ một nửa dự đoán của chính tôi:

| Ca | Trước | Sau | gzip |
|---|---:|---:|---:|
| Timestamp millis + 3 cột | 20.13x | 20.13x | 4.60x |
| Timestamp micros + 1 cột | 24.52x | 24.52x | 2.95x |
| **5% mẫu NaN** | **1.11x** | **13.58x** | 5.27x |
| 5% sentinel -999 | 10.64x | 10.64x | 5.29x |

**Timestamp vốn đã chạy tốt.** Cả millis lẫn micros đều đạt 20x và 24x qua đường thông thường, vì `detect_scale` nhận chúng ở k=0 và stride search tách đúng cột. Không cần đường đi riêng nào. Đã thêm vào corpus và test suite để nó ở nguyên như vậy.

**Sentinel -999 cũng không hỏng.** Nó là số hữu hạn và biểu diễn thập phân được, nên chỉ tạo vài residual lớn mà escape path xử lý được.

**NaN mới là chỗ vỡ thật.** 1.11x trong khi gzip đạt 5.27x.

## Sửa: kênh phụ cho giá trị không scale được

NaN không thể thành số nguyên, và một cái là đủ đẩy cả block sang XOR mode. Giờ chúng đi qua kênh phụ: cờ ngoại lệ thích ứng, giá trị mã hoá theo từng vị trí byte nên các NaN giống nhau gần như miễn phí sau cái đầu tiên. Luồng số nguyên giữ nguyên giá trị trước đó xuyên qua chúng, nên residual hai bên vẫn nhỏ.

Kết quả **13.58x**, vượt gzip 2,6 lần.

## Hai hồi quy tôi tự tạo ra rồi đo ra

Đáng ghi lại vì cả hai đều là bài học chung.

**Chấm điểm chọn scale theo độ lớn delta phá nát dữ liệu xen kẽ.** Bản đầu của tôi chọn scale bằng ước lượng chi phí gồm độ lớn delta stride-1. Cột timestamp micros cạnh cột thập phân rơi từ **24.5x xuống 1.1x**. Nguyên nhân: delta stride-1 xuyên qua các cột xen kẽ là vô nghĩa, đúng cái lý do stride search tồn tại. Tôi đã dùng một tín hiệu bị hỏng để sửa một vấn đề khác. Nay việc chọn scale chỉ nhìn **số mẫu không vừa**, còn độ lớn để stride search lo.

**Phát cờ ngoại lệ vô điều kiện tính phí cho kênh không dùng.** Cảm biến đứng yên mất 40%, từ 2007x xuống 1178x, chỉ vì mỗi mẫu trả một bit thích ứng cho một kênh nó không bao giờ chạm tới. Nay một bit trong header tắt hẳn cờ khi block sạch.

## Bảng cuối

| Corpus | pp | gzip | zstd -3 |
|---|---:|---:|---:|
| sensor-resting | **2006.02x** | 545.55x | 867.40x |
| battery-soc | **147.24x** | 27.87x | 33.27x |
| historian-timestamped | **20.17x** | 4.62x | 4.40x |
| grid-freq | **19.87x** | 9.95x | 7.61x |
| scada-interleaved | **17.61x** | 5.86x | 6.06x |
| sensor-nan-gaps | **13.58x** | 5.25x | 5.30x |
| pv-power | **10.44x** | 4.90x | 4.39x |
| noise-worstcase | 1.14x | 1.06x | 1.06x |

Hồi quy trên corpus cũ đều dưới 0,1%. Test tăng từ 23 lên 26, thêm ca NaN gap, ca toàn bộ non-finite, và ca timestamp xen kẽ.

## Vẫn phải nói thẳng

Toàn bộ vẫn là dữ liệu synthetic tôi tự sinh theo mô hình tôi tự chọn. Hôm nay tôi đã sinh đúng bốn dạng mà tôi *đoán* là hay gặp ngoài đời, và một trong bốn dự đoán đó sai ngay từ đầu. Đó chính là điều dữ liệu thật sẽ làm với những dự đoán còn lại.

## Câu hỏi chưa giải quyết

1. Một file CSV telemetry thật vẫn là thứ có giá trị nhất còn thiếu.
2. Sentinel dạng -999 hiện đi đường thường và tốn vài residual lớn. Nếu ngoài đời chúng dày hơn 5% thì nên cho vào kênh ngoại lệ luôn, nhưng chưa có dữ liệu để biết ngưỡng.
3. `grid-freq` vẫn kém bản Huffman 2% (19.87x so với 20.29x), do bảng hai lượt khớp đúng thống kê block. Chưa sửa.
