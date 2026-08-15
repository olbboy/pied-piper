# Codec `ts`: range coder và dò stride cột

Ngày: 2026-08-14 · 23/23 test pass · `tools/pied-piper/src/codec_ts.{h,c}`

## Kết quả

| Corpus | pp mới | Huffman cũ | gzip | zstd -3 | xz -9 |
|---|---:|---:|---:|---:|---:|
| sensor-resting.f64 | **2007.53x** | , | 545.55x | 867.40x | 2014.10x |
| battery-soc.f64 | **147.24x** | 60.44x | 27.87x | 33.27x | , |
| grid-freq.f64 | 19.87x | **20.29x** | 9.95x | 7.61x | , |
| scada-interleaved.f64 | **17.61x** | , | 5.86x | 6.06x | 9.88x |
| pv-power.f64 | **10.44x** | 10.02x | 4.90x | 4.39x | , |
| noise-worstcase.f64 | **1.14x** | 1.10x | 1.06x | 1.06x | , |

Test 4 GB: round-trip khớp từng bit, RSS nén 32 MB.

## Hai thay đổi

### Dò stride cột

Telemetry thật hầu như luôn xuất ra dạng nhiều cột xen kẽ theo hàng. Lấy hiệu với **mẫu ngay trước** khi đó là vô nghĩa, vì nó lấy dòng điện trừ điện áp. Encoder thử 10 stride, chọn theo bit cost đo được, rồi lấy hiệu với cùng cột ở hàng trước.

Ablation trên corpus 4 cột: **17.61x với stride tự dò, 3.48x nếu ép stride 1**. Gấp 5 lần. Dữ liệu đơn cột không đổi (pv-power giữ nguyên 10.44x).

Nó cũng vượt `xz -9` (9.88x) 78%, vì `xz` phải tự tìm chu kỳ 32 byte bằng khớp chuỗi trong khi codec biết thẳng cấu trúc.

### Range coder thích ứng

Bỏ bảng Huffman 256 ký hiệu cùng escape, thay bằng cờ zero riêng, cây 8 bit cho giá trị nhỏ, và escape sang bucket cho giá trị lớn, tất cả có context theo độ lớn residual trước. Cũng bỏ luôn 1024 bit bảng mỗi block.

## Ba thứ đã thử và đo ra tệ hơn

Ghi cả vào comment mã nguồn để không ai làm lại.

| Thử | Kết quả | Vì sao |
|---|---|---|
| Cho mọi residual qua cây bucket trước | grid-freq mất 2,5% | Cây bucket tính bảy quyết định nhị phân chỉ để nói "đây là số nhỏ" |
| Bỏ cờ zero riêng, để zero đi qua cây 8 bit | battery-soc mất 4% | Cảm biến nghỉ chỉ phát ra zero; đi tám tầng cây để đánh vần "zero" là đắt |
| Ước lượng entropy order-0 để chọn stride/dod | battery-soc 142.7x so với 147.2x | Entropy không nhìn thấy thứ context model làm với zero-run, nên định giá thấp đúng cái mode sinh ra zero-run |

## Chỗ thua bản Huffman

`grid-freq` 19.87x so với 20.29x. Trace đó chỉ có **19 giá trị delta khác nhau**, phân bố mượt và dừng (0 chiếm 19,5%, ±1 chiếm 17%, ±2 chiếm 12%). Bảng Huffman khớp hai lượt vào đúng thống kê của block, còn mô hình thích ứng phải học online.

2% là giá của việc bỏ bảng. Nó đổi lấy 144% trên battery-soc. Chấp nhận.

## Corpus mở rộng

Thêm hai dạng chưa từng phủ: **4 cột xen kẽ** như một bản export SCADA, và **cảm biến đứng yên** với những đoạn hằng số dài xen kẽ bước nhảy. Cả hai đều là synthetic có nhãn mô hình trong `MANIFEST.json`.

## Điều phải nói thẳng

**Vẫn chưa có một byte telemetry thật nào.** Tôi đã tìm trên máy: hai file CSV lớn nhất là audit log của Microsoft 365 và danh sách SharePoint site, không phải chuỗi số. Bảng `data_points` trong DB của repo chỉ có 319 hàng.

Nghĩa là mọi con số ở trên đều đo trên dữ liệu tôi tự sinh theo mô hình tôi tự chọn. Chúng đúng với mô hình đó, nhưng chúng **không phải bằng chứng** rằng codec hoạt động tốt trên telemetry sản xuất. Hai điều dễ sai nhất khi gặp dữ liệu thật: cột timestamp (int64 tăng đều, cần đường đi riêng), và giá trị NaN hoặc sentinel kiểu -999 rải rác làm hỏng decimal detection.

## Câu hỏi chưa giải quyết

1. Một file CSV telemetry thật, dù chỉ vài MB, sẽ trả lời được nhiều hơn tất cả những gì tôi làm hôm nay. Có lấy được từ đâu không?
2. Cột timestamp int64 nên có đường đi riêng (delta hằng số) hay để stride detection tự lo?
3. Sentinel value (-999, NaN) trong dữ liệu thật sẽ đẩy codec sang XOR mode và mất gần hết lợi ích. Có nên tách chúng ra thành một luồng ngoại lệ không?
