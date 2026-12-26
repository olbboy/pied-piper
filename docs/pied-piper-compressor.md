# pied-piper: bộ nén lossless middle-out block-parallel (C99)

Build `make`, test `make test`, test file nặng `make test-heavy`, demo trọn gói `make demo`.

## Sản phẩm là gì

Tài liệu này nói về chế độ thường. Chế độ tỷ lệ cao `-x`, codec `mp3`, lệnh `pp t`/`pp v` và container v3 ở [max-mode.md](max-mode.md).

CLI `pp` nén/giải nén lossless, viết bằng C99 thuần, không phụ thuộc thư viện ngoài. Ba codec của chế độ thường:

| Codec | Dữ liệu mục tiêu | Kỹ thuật |
|---|---|---|
| `ts` | Chuỗi float64 time-series (telemetry BESS/EMS/SCADA) | **Tìm lưới**: giá trị là số đếm nhân một bước (thập phân, phân số như 1/600, số thực bất kỳ, hoặc float32) cộng phần làm tròn → **dò stride cột** → đoán số đếm bằng một trong 8 công thức → range coder thích ứng. Chi tiết ở [mục dưới](#codec-ts-tìm-lưới). Cách cũ (scale int64, hoặc XOR kiểu Gorilla) vẫn được dùng khi nó nhỏ hơn |
| `lz` | Byte tổng quát (text, binary) | LZSS hash-chain thích ứng, **optimal parsing** theo giá bit thật, rep-distance; token mã hóa bằng range coder nhị phân thích ứng với context kiểu LZMA (literal theo byte trước, length và distance qua cây 6 bit); fallback raw block cho dữ liệu không nén được |
| `vid` | Video raw planar (Y4M hoặc raw YUV không header) | Mỗi frame chọn một trong ba chế độ theo bit cost đo được: dự đoán MED (LOCO-I/JPEG-LS), sai phân temporal, hoặc bù chuyển động 16×16; residual mã hóa bằng range coder nhị phân thích ứng qua 32 context, có zero-run |

### Codec `ts`: tìm lưới

Cảm biến gửi một số đếm. Khi tới file, số đó đã bị nhân, dời, làm tròn theo số chữ số rồi làm tròn lần nữa về 53 bit. `src/ts_grid.c` đi ngược lại, mỗi bước là một phép tính chính xác nên máy nào cũng ra giống nhau:

```
q = floor((n * mul + add) / 2^shift) + c      số nguyên đơn vị
v = q / div   hoặc   q * div                  một lần làm tròn IEEE (thêm một lần về float32 nếu cần)
v dời đi u số double liền kề
```

| Phần | Cách làm |
|---|---|
| Tìm bước | lấy mẫu 4.096 giá trị, thử số thập phân, ước chung, bước thực khớp bình phương tối thiểu, rồi phân số gần nhất (liên phân số); chọn theo số bit ước lượng |
| `n` | trừ đi số đoán từ 1 tới 3 giá trị trước **cùng cột**; chu kỳ cột tới 16 |
| `c`, `u` | phần sửa làm tròn; block không cần thì không ghi |
| Ô trống, vô cực, số lạc hẳn | một luồng "có / không" riêng, và bảng 8 giá trị lạ gần nhất |
| Ít hiệu số khác nhau | liệt kê tối đa 255 hiệu số hay gặp, rồi gọi bằng số thứ tự |
| Cột không đổi hoặc trống | vài byte mỗi block |

Byte đầu payload: 0 là thô, 1 là cách cũ, 2 là lưới, 3 là một giá trị duy nhất. `pp` cũ từ chối 2 và 3 bằng báo lỗi, còn `pp` mới đọc được mọi loại. `ts` mặc định tự giải lại và so sau khi nén; tắt bằng `--no-verify`.

#### Bảng nhiều cột

Nếu file là các hàng của một bảng, `src/ts_table.c` dò số cột (tới 1.024), lấy block theo hàng (65.536 hàng, tối đa 32 MB), rồi mã hoá riêng từng cột bằng cách trên. Payload: byte 4, số cột, cỡ từng cột, rồi các cột nối nhau. Với `-x` là phương pháp 9, mỗi cột tự chọn mô hình. Một block bảng dùng được nhiều luồng, nên `pp` giữ ít block hơn trong bộ nhớ.

#### Đoán cột này từ cột kia

Khi mã hoá một cột, `src/ts_join.c` xem cả các cột bên trái nó, vì bộ giải đã có chúng rồi. Có ba cách, và mỗi cột vẫn được thử theo cách cũ rồi giữ bản nhỏ hơn:

| Cách | Làm gì | Hợp với |
|---|---|---|
| Tổng có trọng số | cộng tới 16 hiệu số gần nhất của chính cột với giá trị và hiệu số của tối đa 12 nguồn; nguồn là một cột, hoặc tích, thương, độ dài vector của hai cột | công suất = áp × dòng, cảm biến đặt gần nhau |
| Bằng đúng | cột trùng từng bit với một phép tính trên hai cột kia | tốc độ gió tính từ hai hướng |
| Động cùng lúc | chuẩn bị sẵn cho số lớn khi các cột bên cạnh đang biến động | rung, chuyển động |

Trọng số do bộ nén tìm bằng bình phương tối thiểu, làm tròn thành số nguyên và ghi trong archive. Hai bên dựng dự đoán bằng cùng một hàm. Byte đầu của cột kiểu này là 5 (10 với `-x`); `pp` cũ từ chối bằng báo lỗi.

Khi giải nhiều luồng, cột sau chạy ngay phía sau các cột nó dựa vào, cách vài nghìn hàng: mỗi cột báo tiến độ sau mỗi 4.096 hàng (`wait` và `tell` trong `ts_join.h`). Áp dụng cho mọi bảng `-x`, và cho chế độ thường khi bảng có ít cột; bảng nhiều cột ở chế độ thường được chia thành nhóm cột, nhóm sau vẫn chờ nhóm trước xong.

## Hai điều "middle-out" mua được, và cái giá của nó

Mọi block (512KB ts / 1MB lz) được nén với **zero context** từ block bên cạnh. Nén và giải nén khởi động được ở mọi ranh giới block cùng lúc. Ba hệ quả đo được:

Thứ nhất là thông lượng chia được cho nhiều luồng, output giống nhau ở mọi số luồng. Codec `ts`, 128 MB telemetry, máy ảo 4 nhân, đo ngày 26/12/2026: một luồng nén 69 MB/s (111 nếu bỏ tự kiểm) và giải 160 MB/s; bốn luồng nén 195 và giải 435 MB/s. Con số 792 MB/s một luồng từng ghi ở đây thuộc về một đời codec trước, không còn đúng.

Thứ hai là random-access decode: giải nén một block bất kỳ không cần các block trước. Bảng size trong container chính là chỉ mục. gzip không làm được điều này.

Thứ ba là **streaming với RAM hằng số**. Dữ liệu chảy theo "wave" gồm `nthreads` block, bảng size ghi placeholder rồi patch bằng seek ngược. Bộ nhớ đỉnh là O(nthreads × block size), độc lập kích thước file:

| File | RSS đỉnh nén (ts) | RSS đỉnh nén (lz) | RSS đỉnh giải nén |
|---|---:|---:|---:|
| 64 MB | 33 MB | 120 MB | 12 MB |
| 4 GB | 36 MB | 125 MB | 12–24 MB |

File gấp 64 lần, RAM gần như không đổi. `make test-heavy` khẳng định bất biến này bằng trần RSS 500MB.

Cái giá phải trả: không match xuyên block, nên dữ liệu có dư thừa tầm rất xa mất một phần ratio. Đây là đánh đổi có chủ ý.

## Kết quả benchmark (máy 18 nhân, macOS; Weissman: α=1, baseline gzip -6, đơn vị ms)

### Telemetry (codec ts)

Bảng này đo bằng `ts` đời đầu. Số hiện nay ở [báo cáo 26/12/2026](../plans/reports/benchmark-261226-0400-pied-piper-ts-grid-report.md).

| Corpus | Nguồn gốc | pp ratio | gzip | zstd -3 |
|---|---|---:|---:|---:|
| sensor-resting.f64 | cảm biến đứng yên | **2034.07x** | 545.55x | 867.40x |
| battery-soc.f64 | SoC pin | **150.25x** | 27.87x | 33.27x |
| grid-freq.f64 | tần số lưới | **20.36x** | 9.95x | 7.61x |
| historian-timestamped.f64 | cột timestamp + 3 cảm biến | **20.27x** | 4.62x | 4.40x |
| scada-interleaved.f64 | 4 cột xen kẽ | **17.42x** | 5.86x | 6.06x |
| sensor-nan-gaps.f64 | 5% mẫu mất, ghi NaN | **13.68x** | 5.25x | 5.30x |
| pv-power.f64 | công suất PV | **10.38x** | 4.90x | 4.39x |
| noise-worstcase.f64 | adversarial | 1.14x | 1.06x | 1.06x |

Tất cả đều synthetic, có nhãn mô hình trong `MANIFEST.json`.

### Dò stride cột

Mục này nói về `ts` đời đầu. Cách hiện nay ở mục [Bảng nhiều cột](#bảng-nhiều-cột).

Telemetry thật hầu như luôn được xuất ra dạng nhiều cột xen kẽ theo hàng. Lấy hiệu với **mẫu ngay trước** khi đó là vô nghĩa, vì nó lấy dòng điện trừ điện áp. Encoder thử 10 stride và chọn theo bit cost đo được, rồi lấy hiệu với cùng cột ở hàng trước.

Trên corpus 4 cột xen kẽ: **17.61x với stride tự dò, 3.48x nếu ép stride 1**. Gấp 5 lần, và không ảnh hưởng gì tới dữ liệu đơn cột (pv-power giữ nguyên 10.44x).

Đáng chú ý là nó cũng vượt `xz -9` (9.88x) 78%, vì `xz` phải tự tìm ra chu kỳ 32 byte bằng khớp chuỗi trong khi codec biết thẳng cấu trúc.

### Luồng ngoại lệ cho NaN

Mẫu mất được ghi thành NaN, mà NaN không scale thành số nguyên được. Trước đây chỉ một NaN là đủ đẩy cả block sang XOR mode: trên trace có 5% NaN, pp đạt **1.11x trong khi gzip đạt 5.27x**.

Giờ những giá trị đó đi qua một kênh phụ (cờ ngoại lệ thích ứng, giá trị mã hoá theo từng byte nên các NaN giống nhau gần như miễn phí), còn luồng số nguyên giữ nguyên giá trị trước đó xuyên qua chúng để residual hai bên vẫn nhỏ. Kết quả **13.58x**, tức vượt gzip 2,6 lần.

Một chi tiết đắt giá: cờ ngoại lệ chỉ được phát khi block thực sự có ngoại lệ, báo bằng một bit trong header. Bản đầu phát cờ vô điều kiện và **cảm biến đứng yên mất 40%** (2007x xuống 1178x) chỉ vì trả phí cho một kênh nó không bao giờ dùng.

### Timestamp thì vốn đã chạy tốt

Tôi dự đoán cột timestamp int64 sẽ cần đường đi riêng. Đo ra là không: millis và micros đều đã đạt 20x và 24x qua đường thông thường, vì `detect_scale` chấp nhận chúng ở k=0 và stride search tách đúng cột. Đã thêm vào corpus và test suite để nó ở nguyên như vậy.

Nhưng có một bẫy thật ở đây. Bản đầu của tôi chọn scale bằng cách chấm điểm theo độ lớn delta, và điều đó **phá nát dữ liệu xen kẽ**: cột timestamp micros cạnh cột thập phân rơi từ 24.5x xuống 1.1x, vì delta stride-1 xuyên qua các cột xen kẽ là vô nghĩa, đúng cái lý do stride search tồn tại. Nay việc chọn scale chỉ nhìn số mẫu không vừa, còn độ lớn để stride search lo.

### Ba thứ đã thử và đo ra tệ hơn

Ghi lại để khỏi làm lại. Cho mọi residual đi qua cây bucket trước: mất 2,5% trên grid-freq, vì cây bucket tính bảy quyết định nhị phân chỉ để nói "đây là số nhỏ". Bỏ cờ zero riêng, để zero đi qua cây 8 bit: mất 4% trên battery-soc. Dùng ước lượng entropy order-0 để chọn stride và bậc hiệu: **tệ hơn** (battery-soc 142.7x so với 147.2x), vì entropy không nhìn thấy thứ context model làm được với zero-run, nên nó định giá thấp đúng cái mode sinh ra zero-run.

### Độ sâu cây là thứ phải trả tiền

`grid-freq` từng là chỗ duy nhất bản range coder thua Huffman (19.87x so với 20.29x). Truy nguyên bằng cách đo thẳng bit đi đâu, chứ không đoán:

| | bit/mẫu |
|---|---:|
| entropy order-0 của residual | 3.084 |
| cờ zero thực chi | 0.722 |
| cây ký hiệu thực chi | 2.496 |
| lý tưởng cho phần ký hiệu | 2.374 |

Cây tốn dư 5%. Không phải chi phí học, không phải tốc độ thích ứng (quét `RC_MOVE_BITS` xác nhận 5 đã tối ưu), cũng không phải context (đo entropy có điều kiện: thêm dấu residual trước chỉ đáng 0,02%). **Là độ sâu cây**: mỗi trong tám tầng mang sai số ước lượng riêng và chúng cộng dồn dọc đường đi.

Giá trị nhỏ nay đi qua cây 4 tầng và chỉ thoát sang cây rộng khi buộc phải. `grid-freq` lên **20.36x**, vượt bản Huffman. Quét độ rộng cây từ 3 đến 6 bit cho thấy 4 là điểm cân bằng; chênh lệch giữa các lựa chọn dưới 1%.

Một phát hiện phụ trong lúc truy nguyên: **bảng giá của range coder ước lượng thấp 2,6%** so với logarit chính xác, vì logarit dốc đúng ở vùng mà một mô hình đã thích ứng dành phần lớn thời gian. Bảng nay được đánh chỉ số mịn gấp bốn. Nó không đổi kết quả của optimal parser trong `lz` (parser chỉ so sánh tương đối) nhưng một hàm giá sai là cái bẫy ngầm cho bất kỳ ai mở rộng parser sau này.

### Dữ liệu tổng quát (codec lz)

| Corpus | Loại | pp ratio | gzip | zstd -3 | pp Weissman |
|---|---|---:|---:|---:|---:|
| reports-text.dat | thật (repo này), markdown | **4.58x** | 3.12x | 3.92x | 1.36 |
| sqlite-db.dat | thật (repo này), binary | **4.70x** | 3.81x | 4.17x | 0.95 |

So với `xz -6` ở cùng cửa sổ 1 MB (4.93x và 5.08x), pp còn kém 7%. Trước khi có optimal parsing khoảng cách đó là 11%.

### Optimal parsing

Parse greedy chọn match dài nhất ở mỗi bước, kể cả khi nhận một match ngắn hơn bây giờ sẽ cho match tốt hơn nhiều ở bước sau, hoặc khi nhận một literal sẽ giữ được rep-distance. Bộ parse hiện tại lập kế hoạch trước một cửa sổ 1024 vị trí bằng quy hoạch động, dùng **giá bit thật lấy từ chính mô hình đang chạy** (range coder cho phép hỏi một bit tốn bao nhiêu phần mười sáu của bit), rồi đi theo đường rẻ nhất.

Bộ tìm match trả về các cặp (độ dài, khoảng cách) **phân biệt** thay vì mọi độ dài trung gian: với cùng một khoảng cách thì match dài hơn luôn lợi hơn, nên thử hết mọi độ dài chỉ tốn thời gian. Đo được: chỉ mất 1% tỷ lệ nhưng nhanh gấp 6 lần.

Giá phải trả là tốc độ: 4,5 MB/s mỗi block thay vì 54 MB/s của greedy. Đây là đánh đổi cố hữu của optimal parsing, và nó nằm cùng hạng với chế độ tỷ lệ cao của các công cụ khác (`xz -6`, `zstd -19`). Vì block chạy song song nên wall-clock trên file lớn vẫn chia theo số nhân.

### Dữ liệu đã nén sẵn: zip, mp4, jpeg

| File | pp | gzip | zstd | xz -1 |
|---|---:|---:|---:|---:|
| zip 701 MB (blend + png) | 1.095x | 1.091x | 1.094x | 1.106x |
| zip 135 MB (jpg) | 1.000x | 1.000x | 1.000x | 1.000x |
| mp4 678 MB (H.264) | 1.001x | 1.001x | 1.001x | 1.001x |

Mọi công cụ **tổng quát** đều đứng ở 1.0x–1.1x. Đó là kết quả đúng cho loại công cụ này: chúng chỉ thấy byte, mà byte đã là đầu ra của một entropy coder.

Nhưng đó không phải giới hạn của dữ liệu. Bộ nén hiểu định dạng giải ngược lớp entropy coding rồi mã hoá lại bằng mô hình tốt hơn, vẫn khôi phục khớp từng byte:

| Dữ liệu | `pp -k lz` | Bộ nén hiểu định dạng |
|---|---:|---:|
| JPEG, 54 ảnh | giảm 2,87% | giảm 18,30% (Lepton), **22,19%** (`pp -k jpg`) |
| MP3, 15 file | giảm 0,68% | giảm 15,21% (dx-audio V2), **18,05%** (`pp -k mp3`) |

H.264 chưa được đo theo cách này.

**Nén thật một file zip đòi hỏi mở bung luồng deflate bên trong.** Hai cách đã thử đều không đủ; cách thứ ba có lãi và giờ là codec `zip` ([mô tả](max-mode.md#zip-docx-gzip-png)). Mã đo của cách transcode nằm trong `bench/deflate-transcode/`.

Đo trên một archive docx 7,5 MB: mở bung hoàn toàn cho 20,4 MB XML, nén lại bằng `xz -9` ra 4,3 MB, tức **1,72x** so với 1,018x khi nén thẳng. Cơ hội là thật. Nhưng muốn lossless thì phải tái tạo đúng từng bit luồng deflate gốc.

**Tái tạo bộ encode.** Lưu "zlib level 6" rồi chạy lại. Đo trên 240 luồng thuộc ba archive thật, thử mọi level và mọi strategy của zlib: **tái tạo được 2**. File thật do những bộ deflate khác zlib sinh ra.

**Transcode bitstream.** Giữ nguyên parse của deflate, chỉ thay tầng entropy. Đúng theo cấu tạo, và bộ parse đã viết xong xử lý được archive thật: **243 trên 243 luồng tái tạo khớp từng byte**. Nhưng bảng Huffman của deflate vốn đã khớp riêng cho từng block, nên mã hóa lại cùng bộ token bằng range coder có context chỉ đáng **1,010x**.

Nếu lưu nguyên token thì phải giữ **cả** token (7,4 MB) **lẫn** nội dung nén lại (4,3 MB), tức nhiều hơn chính archive 7,4 MB ban đầu. Bản trước của tài liệu này kết luận từ đó rằng con đường bị chặn. Kết luận ấy **sai**, vì không cần lưu nguyên token.

**Dự đoán rồi lưu phần sai.** Đoán bộ encode gần đúng nhất, chạy lại, và chỉ lưu những chỗ nó khác luồng gốc. Bộ encode không cần khớp hoàn toàn. Đo bằng `preflate-rs` 0.7.6, khôi phục khớp từng byte:

| Nguồn deflate | zlib tái tạo đúng | Phần sửa sai / deflate | Lãi ròng, nội dung nén bằng `xz -9e` | Bằng `pp -k lz` |
|---|---:|---:|---:|---:|
| 7-Zip -mx9 | 0/27 | 12,4% | 1,172x | 1,150x |
| Zopfli | 0/27 | 11,9% | 1,175x | 1,154x |
| libdeflate -6 | 0/27 | 4,2% | 1,337x | 1,310x |
| pptx mẫu của python-pptx | 0/34 | 6,3% | 2,891x | 2,828x |
| kotlin-stdlib.jar (400 luồng đầu, 1 luồng lỗi bị loại) | 40/40 | 3,4% | 2,075x | 1,667x |

Lãi ròng đã trừ phần sửa sai, chưa tính khung zip, và nội dung được nén gộp nên hưởng cả trùng lặp giữa các file. Archive docx 7,5 MB ở trên **chưa** được thử bằng cách này. Bảng đầy đủ ở [báo cáo kiểm định dx-audio](../plans/reports/benchmark-261225-0906-pied-piper-dx-audio-independent-audit-report.md).

Trong 1,72x của archive docx, phần 1,18x chỉ đơn giản là cửa sổ 64 MB so với block 1 MB của pp. Đó là cái giá của tính độc lập block, không phải chuyện deflate.

## Video: codec `vid`

Chạy `make demo-video` để tái lập. So với FFV1 và x264-lossless, tức những công cụ người ta thực sự dùng cho video raw:

| Nội dung (640×480 yuv420p, 5s) | pp -k vid | pp -k lz | FFV1 | x264 -qp 0 |
|---|---:|---:|---:|---:|
| Cảnh tĩnh, vùng chuyển động nhỏ | 252.21x | 263.14x | 126.10x | **320.96x** |
| Chi tiết dày kiểu ảnh chụp | **4.36x** | 3.07x | 3.64x | **5.32x** |
| Chi tiết + nhiễu cảm biến | 1.54x | **1.62x** | 1.54x | 1.53x |
| MP4 H.264 đã nén | không áp dụng | 1.00x | không áp dụng | không áp dụng |

Vị trí trung thực: hơn FFV1 **2 lần** trên cảnh tĩnh và 20% trên ảnh chụp, ngang FFV1 trên nhiễu, và chạy nhanh hơn ở mọi lớp. x264 vẫn dẫn trên hai lớp còn lại.

Trên nội dung tổng hợp cực phẳng, `-k lz` vẫn nhỉnh hơn `-k vid` vì nó tìm được chuỗi byte lặp y hệt giữa các frame mà predictor không thấy (cảnh tĩnh 263.14x so với 252.21x, khoảng cách đã thu từ 49x xuống 11x). Trên nhiễu cảm biến `-k lz` cũng vượt lên (1.62x so với 1.54x). Nếu nội dung là màn hình tĩnh, render tổng hợp hay nhiễu nặng, hãy thử cả hai và giữ bên nhỏ hơn.

### Trên footage thật 1080p60

30 giây gameplay LCK 2026 giải ra raw (5,21 GB, 1799 frame 1920x1080 yuv420p):

| Công cụ | Kết quả | Tỷ lệ | Thời gian |
|---|---:|---:|---:|
| x264 -qp 0 | 204.489.322 B | **27.36x** | 6.3s |
| **pp -k vid** | **384.733.106 B** | **14.54x** | 9.6s |
| FFV1 -level 3 | 774.771.832 B | 7.22x | 3.5s |
| zstd -3 -T18 | 1.629.567.277 B | 3.43x | 1.0s |

pp vượt FFV1 **101%**. x264 vẫn hơn pp 1,9 lần. RSS 466 MB trên file 5,21 GB, round-trip khớp từng bit.

**Con số này đi theo cửa sổ 30 giây được chọn**, mà lần đo trên không ghi lại mốc cắt. Cắt lại từ cùng file nguồn: lấy từ giây 0 (dính intro gần như trống) cho 16.887x, lấy từ giây 300 (giữa trận) cho 9.611x. Ai đo lại nên ghi kèm mốc `-ss`, vì chênh lệch giữa hai cửa sổ lớn hơn mọi thay đổi codec từng đo được.

**Con số 14,54x bị thổi lên** vì nguồn đã qua nén lossy rồi giải ra: encoder H.264 ở 4,33 Mbps đã xóa phần lớn nhiễu tần số cao nên frame giải ra dễ dự đoán hơn raw camera thật nhiều. Đối chiếu với corpus có nhiễu cảm biến, pp chỉ đạt 1,54x. Cũng nên nhớ nén lossless đoạn này cho 367 MB trong khi chính nó ở dạng H.264 chỉ 11,0 MB, tức lớn hơn 33 lần. Lossless là để lưu trữ và làm trung gian sản xuất, không phải để phân phối.

### Codec làm gì

Mỗi frame chọn một trong ba chế độ theo bit cost đo được. **SPATIAL** dùng predictor MED của JPEG-LS và FFV1: lấy `a` trái, `b` trên, `c` chéo trên-trái, nếu `c ≥ max(a,b)` thì đoán `min(a,b)`, nếu `c ≤ min(a,b)` thì đoán `max(a,b)`, còn lại đoán `a+b-c`. **TEMPORAL** lấy sai phân với frame trước **trong cùng block**, không bao giờ vượt ranh giới block, nên tính độc lập của block được giữ nguyên. **MOTION** chia frame thành macroblock 16×16, mỗi block tìm vector riêng trong frame trước, rồi lấy sai phân theo vector đó.

Sai phân temporal chỉ đúng khi cảnh đứng yên; lia máy hoặc vật thể di chuyển làm nó vô dụng. Trên footage thật, thêm MOTION đưa tỷ lệ từ 11.64x lên 13.53x. Vector mã hóa bằng hiệu với block bên trái rồi zigzag, vì block cạnh nhau di chuyển cùng hướng nên hiệu dồn hết về 0.

Vector ở đơn vị **nửa pixel**: tìm nguyên pixel trước bằng log search (tầm ±16 pixel, khởi từ vector của block trái và trên), rồi quét tám vị trí nửa pixel quanh kết quả. Chuyển động thật hiếm khi rơi đúng vào một pixel trọn vẹn, nên nội suy tham chiếu lên lưới nửa pixel xóa được cái viền mà vector nguyên pixel để lại. Trên footage thật điều này cho 14.11x lên **14.54x**, và còn **nhanh hơn** (10,6s xuống 9,6s) vì residual nhỏ hơn nghĩa là ít ký hiệu phải mã hóa hơn, bù thừa chi phí nội suy. Chroma dùng chung vector chia theo hệ số subsample, vẫn ở đơn vị nửa pixel của chính nó.

Nội suy là bilinear với làm tròn số nguyên cố định để hai đầu ra cùng một byte. Bộ lọc 6-tap kiểu H.264 đã được thử và **tệ hơn** (14.516x so với 14.544x) đồng thời chậm hơn 17%: bilinear làm mượt, mà bộ encode lossy sinh ra các frame này cũng đã làm mượt sẵn, nên bộ lọc sắc hơn đi ngược đặc tính dữ liệu; tầm với rộng của nó còn thu hẹp vùng vector dùng được ở rìa khung hình. Trên footage camera raw thật thì cán cân có thể khác.

Quyết định chế độ dựa trên **ước lượng entropy** của từng ứng viên: entropy order-0 của các literal cộng chi phí zero-run, chứ không phải tổng độ lớn residual. Khác biệt này quan trọng: dùng tổng độ lớn, bộ chọn lấy MOTION trên nội dung phẳng và gradient nơi kết quả mã hóa thực tế lại tệ hơn. Tìm kiếm chuyển động là bước đắt nhất nên nó bị bỏ qua khi frame đã mã hóa rẻ sẵn.

Dùng thẳng bảng giá của range coder để chấm điểm ứng viên đã được thử **bốn cách**: trên mô hình đang chạy, trên mô hình sạch có thích ứng dọc đường, cũng vậy nhưng tính phẳng cho trường vector, và trên bản sao mô hình đang chạy có thích ứng. Cả bốn đều ra 14.30x trên footage 1080p thật nơi ước lượng entropy đạt 14.54x, đồng thời tốn thêm 62% thời gian nén. Nhưng cảnh tĩnh tổng hợp lại **cải thiện**. Hai kết quả trái chiều đó là thật, và cách hoà giải chúng là đừng chọn một bên: mỗi block **thử cả hai rồi giữ bên nhỏ hơn**, nên phần giá không bao giờ làm mất byte, chỉ có thể tốn thêm thời gian.

Việc còn lại là đừng tốn thời gian đó ở chỗ vô ích. Lượt giá chỉ chạy khi block thoả **hai** điều kiện đo được, không phải theo nhãn nội dung:

- Block đã nén qua 64x, tức đang ở vùng phẳng — cùng ngưỡng mà ứng viên `lz` dùng.
- Ước lượng **không phân định được**: hai ứng viên tốt nhất của ít nhất một frame chênh nhau dưới 20%.

Điều kiện thứ hai mới là điều kiện quan trọng, và nó đến từ đo đạc. Chỉ có điều kiện thứ nhất thì trên footage thật cổng vẫn mở ở 19 trên 180 block — những đoạn intro gần như trống, nén 1400x — và ở cả 19 block giá cho ra **đúng cùng kích thước** trong khi ngốn thêm 4 giây mỗi block, đủ để nhân đôi thời gian nén cả file. Lý do rõ khi nhìn số: ở đoạn trống, TEMPORAL thắng cách biệt quá xa nên không thước đo nào lật nổi.

Đo sau khi có cả hai cổng:

| Nội dung | Trước | Sau | Thời gian |
|---|---:|---:|---:|
| Cảnh tĩnh 640×480 | 246.099x | **252.206x** | 0,08s → 0,18s |
| Chi tiết dày | 4.361x | 4.361x (byte y hệt) | không đổi |
| Chi tiết + nhiễu | 1.539x | 1.539x (byte y hệt) | không đổi |
| LCK 1080p60, cửa sổ có intro | 16.887x | 16.887x (byte y hệt) | 15,8s → 15,9s |
| LCK 1080p60, cửa sổ giữa trận | 9.611x | 9.611x (byte y hệt) | 12,6s → 13,1s |
| Screen capture 1080p30 | 137.088x | 137.088x (byte y hệt) | 2,23s → 2,19s |
| Render 3D 2048², 24fps | 12.208x | 12.208x (byte y hệt) | không đổi |
| Video quảng bá 1080p25 | 33.281x | **33.332x** | 1,64s → 1,73s |

#### Ngưỡng 20% được quét lại trên corpus thứ ba

Ngưỡng ban đầu đặt theo một quan sát **sai**: rằng mọi quyết định giá lật đều có biên dưới 15%. Corpus thứ ba bác bỏ điều đó — clip quảng bá có 7 lần lật với biên tới 93%. Nhưng quét thẳng ngưỡng cho thấy con số 20 vẫn đúng, chỉ vì lý do khác:

| Ngưỡng | Cảnh tĩnh | Quảng bá | Screen capture | LCK có intro |
|---|---:|---:|---:|---:|
| 5% | 274.065 B | 23.349.222 B | — | — |
| 10% | 274.065 B | 23.329.505 B | — | — |
| 15% | 274.065 B | 23.329.505 B | — | — |
| **20%** | **274.065 B** | **23.328.756 B** | 2,19s | 15,6s |
| 40% | 274.065 B | 23.328.756 B | 2,19s | 15,6s |
| bỏ cổng | 274.065 B | 23.328.756 B | 6,11s | 31,8s |

Dưới 20% thì **mất byte**, trên 20% thì **không được byte nào** mà tốn tới 2,8 lần thời gian, trên bảy lớp nội dung đã đo.

#### Lớp thứ tám: có lật ngoài biên thật

Phát biểu "chưa lần lật nào ngoài biên làm output nhỏ đi" cũng **sai**, và lần này sai vì có phản ví dụ dựng được. Tìm bằng cách quét tham số đúng cơ chế mà entropy order-0 mù: residual dồn cụm trong không gian. Nền tĩnh cộng một vùng gradient lớn trôi chậm:

```bash
ffmpeg -f lavfi -i "color=c=0x203040:size=1280x720:rate=30" \
  -f lavfi -i "gradients=s=560x315:r=30:speed=0.05" \
  -filter_complex "[0:v][1:v]overlay=100:100" -t 4 -pix_fmt yuv420p drift.y4m
```

Clip này có ba block giá thắng ở biên 20, 24, 27 — ngoài cổng. Bỏ cổng biên cho 185.72x lên 187.71x, tức **1,06%** đang bị bỏ lại. Hai biến thể kích thước khác cho 0,85% và 0,09%.

Nhưng **không ngưỡng vô hướng nào lấy được chỗ đó**, vì các miền chồng lên nhau:

| Nhóm block | Dải closest |
|---|---|
| Thắng ngoài biên (drift) | 20–31 |
| Lãng phí, video quảng bá | 22–41 |
| Lãng phí, screen capture | 57–98 |
| Lãng phí, gameplay đoạn trống | 97–99 |

Nới lên 35 lấy được phần lớn số byte đó, nhưng tốn **+60%** thời gian nén trên cửa sổ quảng bá có block gần hoà trong đúng dải đó (0,25s lên 0,40s), mà không được byte nào ở đấy. Nới lên 50 lấy nốt phần còn lại và tốn 2,3 lần thời gian trên cùng nội dung đó.

Giữ 20. Phần bỏ lại là **thời gian mua byte ở lớp hiếm, trả bằng thời gian ở lớp thường**, và nhờ luật giữ-bên-nhỏ-hơn nên nó chỉ là cơ hội bỏ lỡ, không bao giờ là byte mất đi.

Bài học vẫn giữ nguyên, chỉ rõ hơn một tầng: **quyết định chế độ và quyết định parse là hai bài toán khác nhau.** Parser của `lz` so sánh nhiều lựa chọn nhỏ dưới một mô hình gần như đứng yên giữa chúng, nên giá thật đúng là thứ cần dùng ở đó. Quyết định chế độ so sánh nguyên frame với thống kê khác hẳn nhau, và ở đó thước đo tự chứa là tín hiệu bền hơn — **trừ khi nó không phân định được**, và đó đúng là lúc đáng hỏi ý kiến thứ hai.

Residual mã hóa bằng **range coder nhị phân thích ứng** kiểu LZMA, xác suất 11 bit. Hai lý do thay canonical Huffman. Một ký hiệu Huffman tốn tối thiểu một bit trọn vẹn, mà trên video đã dự đoán thì phân bố nhọn đến mức sàn đó là tổn thất chính. Và mô hình thích ứng **không cần truyền bảng nào cả**, trong khi bảng độ dài mã trước đây tốn vài trăm byte mỗi block.

Điều đó mở ra thứ quan trọng hơn: **context trở nên gần như miễn phí**. Với Huffman, mỗi context là một bảng phải truyền nên số context hữu ích bị chặn ở 8. Giờ lưới context là **32**, gồm 16 mức hoạt độ nhân với luma/chroma. Hoạt độ tính từ hai residual láng giềng đã mã hóa, không phải từ pixel. Đo trên chi tiết dày: không context 2.20 bit/pixel, context từ pixel 1.55, context từ residual 1.58. Chênh 0.03 bit là giá rẻ để decoder chọn mô hình chỉ từ dữ liệu đã giải mã, không phải đan xen dựng lại pixel.

Hai thứ đã thử và **không** hiệu quả, ghi lại để khỏi làm lại: thêm chiều thứ ba là chế độ frame (96 context) cho 14.105x so với 14.112x, vì quá nhiều context làm loãng thống kê; và zigzag residual trước khi vào cây bit tệ hơn 0,1%, vì mỗi nút của cây thích ứng tự học ngưỡng của nó, không cần ký hiệu được sắp sẵn theo độ lớn.

Zero-run vẫn cần dù đã có range coder: một residual 0 với xác suất 0,9 tốn 0,15 bit, nhân với 3,1 triệu pixel của một frame tĩnh vẫn ra 58 KB. Mã run biến nó thành vài token.

Mỗi block còn được nén thử bằng `lz` và bên nào nhỏ hơn thì thắng, ghi trong byte type của block. Ứng viên `lz` chỉ được cấp bộ đệm khi block đúng một frame, tức khi temporal không khả dụng, và chỉ chạy khi bản dự đoán đã nhỏ hơn 1/64 đầu vào. Lý do: trên video nhiều frame, temporal đã thay thế hoàn toàn vai trò của `lz`. Đo trên 5,21 GB footage thật, tắt hẳn ứng viên đó cho kích thước giống hệt (chênh 0,005%) nhưng nhanh hơn 28 lần và tốn RAM ít hơn 3 lần.

Kích thước block tính theo **số frame** (mặc định 10), không theo byte. Bản đầu đặt ngưỡng 2 MB nên ở 1080p (frame 3,1 MB) mỗi block chỉ chứa một frame và temporal bị vô hiệu hóa hoàn toàn; lỗi này chỉ lộ ra khi test trên video thật độ phân giải thật. Ngân sách RAM cho wave giới hạn 768 MB, khi vượt thì giảm số block chạy song song chứ không rút ngắn GOP, vì throughput là thứ rẻ hơn để đánh đổi.
### Cơ chế, đo trên frame đầu mỗi clip

| Nội dung | Match TB của LZ | bit/pixel nếu dùng LZ | bit/pixel nếu dùng dự đoán |
|---|---:|---:|---:|
| Cảnh tĩnh | 606.7 B | 0.05 | 0.03 |
| Chi tiết dày | 8.3 B | 3.83 | 2.02 |
| Nhiễu cảm biến | 6.0 B | 6.37 | 5.30 |

LZ trả một khoản cố định khoảng 28 bit cho mỗi match token. Khi match dài hàng trăm byte, khoản đó gần như miễn phí. Khi chi tiết tự nhiên kéo match trung bình xuống 8 byte, token tốn gần bằng chính lượng dữ liệu nó thay thế, và predictor thắng vì nó không cần lặp y hệt.

### Định dạng đầu vào

Y4M tự mô tả nên chỉ cần `pp c -k vid in.y4m out.pp`. Video raw không header, dạng mà cảm biến và card capture thường xuất ra, dùng `-g`:

```bash
pp c -g 1920x1080 raw.yuv out.pp        # mặc định 420
pp c -g 640x480:422 raw.yuv out.pp      # 420 | 422 | 444 | mono
```

Header Y4M và các marker `FRAME\n` được lưu trong meta section của container rồi tái tạo lúc giải nén, nên chúng không tốn byte nào trên mỗi frame. Marker có tham số thì codec từ chối và nói rõ, thay vì đoán.

## Cấu trúc mã

```
pied-piper/
├── Makefile                      # make / test / test-heavy / corpus / demo
├── src/
│   ├── pp_main.c      # CLI, container PPMO v2, wave streaming, CRC combine
│   ├── bitio.h        # bit reader/writer MSB-first
│   ├── crc32.h        # CRC-32 slice-by-8 + crc32_combine
│   ├── huffman.h      # canonical Huffman dùng chung (ts và lz)
│   ├── rangecoder.h   # range coder nhị phân thích ứng kiểu LZMA (vid)
│   ├── y4m.h          # parse header Y4M và geometry raw
│   ├── codec_ts.{h,c} # codec time-series: chọn giữa lưới và cách cũ (INT + XOR)
│   ├── ts_grid.{h,c}  # tìm lưới của cột, mã hoá số đếm
│   ├── ts_table.{h,c} # dò số cột, tách bảng ra từng cột
│   ├── ts_join.{h,c}  # đoán một cột từ các cột bên trái
│   ├── ts_mix.{h,c}   # trộn ngữ cảnh trên lưới, chỉ dùng với -x
│   ├── codec_lz.{h,c} # codec LZSS + length/distance entropy coding
│   ├── codec_vid.{h,c}# codec video: MED/temporal/motion + context + range coder
│   ├── block_max.{h,c}# chọn phương pháp cho từng block của container v3
│   ├── cm*.{h,c}      # trộn context, mã hoá số nguyên, bình phương tối thiểu; cm_avx2.h: bản AVX2 của vòng lặp trong cùng
│   ├── codec_cm.{h,c}, codec_tsx.{h,c}, codec_vidx.{h,c}   # lz, ts, vid của -x
│   └── codec_mp3.{h,c}, mp3_*.{h,c}   # tháo khung MP3, dự đoán, bảng Huffman
├── tests/
│   ├── test-roundtrip.sh   # 27 test: edge case, mọi chroma, corruption sweep
│   ├── test-max.sh         # 58 test cho -x, mp3, t, v, tự nhận codec
│   ├── test-ts.sh          # 13 test cho ts: cột đủ kiểu, bảng, archive đời cũ, archive bị phá
│   ├── test-fuzz.sh, fuzz-decode.c   # phá bộ giải dưới ASan + UBSan
│   └── test-heavy.sh       # 4GB round-trip + trần RSS
└── bench/
    ├── gen_corpus.py       # corpus telemetry tổng hợp, có manifest
    ├── gen_video_corpus.sh # corpus video qua ffmpeg (raw y4m + mp4 đã nén)
    ├── demo-video.sh       # pp vs FFV1 vs x264 trên 3 lớp nội dung
    ├── bench-max.py, max-corpus.json # đo -x và mp3 trên corpus có SHA-256
    ├── benchmark.py        # ratio/throughput/Weissman vs gzip/zstd/lz4
    └── demo.sh             # demo một lệnh
```

## Định dạng container PPMO v2

Header 32 byte (magic, version, codec, orig_size, crc32, block_bytes, nblocks, tail_len) + `u32 meta_len` và meta bytes (rỗng với ts/lz, chứa geometry và header Y4M với vid) + bảng `u32 comp_size[nblocks]` + payload các block + tail raw (phần dư <8 byte của ts). Bảng size chính là chỉ mục random-access. Khi nén streaming, bảng được ghi placeholder rồi patch bằng `fseek` ngược, nên định dạng trên đĩa không đổi.

## Bất biến an toàn

Round-trip luôn bit-exact, và CRC32 của toàn stream được kiểm trước khi coi là thành công. Test corruption quét mọi vị trí byte trong file nén và giữ đúng một quy tắc: **không bao giờ thoát mã 0 với output sai**. Byte hỏng rơi vào ô bảng Huffman không dùng đến thì output vẫn đúng và chấp nhận là hợp lệ; mọi trường hợp khác phải bị từ chối và file output bị xóa.

## Lộ trình tiếp theo

Xem [ROADMAP.md](../ROADMAP.md).
