# Bài toán đang mở

Mỗi mục ghi điều đã đo được và mốc cần vượt, để biết khi nào là xong. Thứ tự theo giá trị ước lượng, không phải lịch phát hành.

## 1. PNG và ảnh không mất dữ liệu

**Đã biết:** từ 27/12/2026, PNG có mô hình riêng cho điểm ảnh. Trên 87 ảnh thật giữ riêng để kiểm, `drea` giảm 50,07%, nhỏ hơn WebP lossless 28,1% và JPEG XL 23,0%, mà vẫn dựng lại đúng file ([báo cáo](plans/reports/benchmark-261227-2300-pied-piper-png-report.md)). Từ khi có mô hình riêng cho ảnh chụp thì là 49,90%. Trên 55 ảnh từ PyPI, một nguồn khác hẳn: giảm 56,07%, nhỏ hơn WebP 26,6% và JPEG XL 21,6%. Ngày 28/12/2026, 87 ảnh đó nén nhanh hơn 2,07 lần và giải nhanh hơn 1,45 lần, kích thước gần như không đổi; 55 ảnh từ PyPI thì 1,84 và 1,27 lần (báo cáo [mô hình điểm ảnh](plans/reports/benchmark-261228-1300-pied-piper-png-speed-report.md), [dữ liệu ngoài điểm ảnh](plans/reports/benchmark-261228-1330-pied-piper-png-layers-report.md)).

**Còn thiếu:** mốc nhanh gấp đôi đạt trên bộ giữ riêng, chưa đạt trên bộ PyPI. Ảnh interlace đi đường cũ. Ảnh chụp cỡ lớn nhỏ hơn JPEG XL 16,0% (28/12/2026), nhưng mất khoảng 40 giây tới hơn 3 phút mỗi chiều, còn JPEG XL giải trong vài giây (báo cáo [phép đo](plans/reports/benchmark-261228-1700-pied-piper-png-photo-report.md), [mức zlib](plans/reports/benchmark-261228-1830-pied-piper-png-level-report.md)).

**Mốc:** ~~nén 87 ảnh giữ riêng nhanh gấp đôi bản ngày 27/12/2026 mà không lớn thêm quá 0,5%~~ (đạt), ~~và có số đo trên ảnh chụp cỡ lớn~~ (đạt). ~~`drea` không lớn hơn JPEG XL ở ảnh nào của bộ ảnh chụp~~ (đạt: nhỏ hơn ở cả 15 ảnh). ~~Nén và giải ảnh chụp nhanh hơn~~ (đạt ở 16 trong 21 ảnh: 2,1–2,8 lần, [báo cáo](plans/reports/benchmark-261228-2100-pied-piper-png-photo-speed-report.md)). Mốc tiếp theo: năm ảnh chụp còn lại, có nhiều vùng lặp, cũng nhanh gấp đôi mà không lớn thêm quá 0,5%.

## 2. Zip và docx thật

**Đã biết:** từ 26/12/2026, 84 file văn phòng thật giữ riêng để kiểm giảm 58,49%, so với 48,10% của preflate + Lepton + `zpaq -m5` ([báo cáo](plans/reports/benchmark-261226-1100-pied-piper-office-report.md)). Phần đoán sai của 7-Zip còn 1–2% cỡ luồng. Cả hai mốc cũ đều đạt; archive docx 7,5 MB từng thất bại thì chưa đo được vì không có file. Mọi file đo đều từ một nguồn (Apache POI).

**Đã sửa:** file duy nhất từng thua, một pptx nhiều ảnh chụp màn hình, nay còn 37.000 byte so với 62.108 của đối thủ ([báo cáo](plans/reports/benchmark-261226-1400-pied-piper-jumps-report.md)). Cả 84 file giảm 59,06%, và `drea` nhỏ hơn đối thủ ở mọi file. Với mô hình điểm ảnh cho PNG thì giảm 62,02%. Từ 30/12/2026, khi bảng tính được đọc theo cột và ảnh GIF được mở ra, thì giảm 63,79% ([báo cáo](plans/reports/benchmark-261230-1945-drea-excel-gif-report.md)).

**Mốc:** ~~đo trên file từ một nguồn khác POI~~ (đạt ngày 30/12/2026: 230 file từ NapierOne giảm 66,6%, và trên 194 file có số của paq8px thì `drea` nhỏ hơn ở 161 file, [báo cáo](plans/reports/benchmark-261230-2300-drea-napierone-office-gif-report.md)); nhanh gấp đôi mà không lớn thêm quá 0,5%.

## 3. Tốc độ của `-x` và `mp3`

**Đã biết:** 0,13–0,9 MB/s mỗi luồng (telemetry 1,6–6), giải chậm gần như nén.

**Mốc:** nhanh gấp đôi mà file không lớn thêm quá 0,5%, hoặc một mức trung gian giữa `lz` và `-x`.

## 4. An toàn với file lạ

**Đã biết:** `make fuzz` chạy libFuzzer trên cả bốn đường vào, trong CI chạy 4 phút cho mỗi pull request và mỗi lần vào `main`. Bốn lỗi có từ trước đã được tìm ra và sửa. File độc vẫn có thể bắt bộ giải chạy lâu.

**Mốc:** độ phủ đứng yên sau 24 giờ chạy liên tục, giới hạn được thời gian giải theo cỡ archive, và một người ngoài dự án kiểm lại.

## 5. Kiểm chứng trên máy khác

**Đã biết:** archive của `-x`, `mp3`, `jpg` và `zip` trùng hash giữa gcc và clang ở nhiều mức tối ưu. Từ 27/12/2026, CI chạy bộ test trên Linux ARM64 và macOS Intel, và 190 file mẫu cho archive trùng từng byte trên mọi máy, kể cả macOS chip Apple ([báo cáo](plans/reports/test-261227-0940-pied-piper-arm-macos-report.md)). Từ 29/12/2026, chip Apple được kiểm bằng tay thay vì qua CI, vì GitHub thường thiếu máy loại này. Bản gcc trên ARM Linux nay ngang bản `-O3` mà không cần thêm cờ ([số đo](plans/reports/benchmark-261227-1130-pied-piper-arm-macos-speed-report.md)). Windows x86-64 cũng đã kiểm, với gcc và clang ([báo cáo](plans/reports/test-261227-1600-pied-piper-windows-report.md)). Máy big-endian (IBM Z) giả lập bằng QEMU đạt cả bộ test và cho archive trùng từng byte ([báo cáo](plans/reports/test-261227-1930-pied-piper-big-endian-report.md)).

**Mốc:** ~~`make bench-max-check` báo `0 differ` trên ARM64~~ (đạt ngày 27/12/2026, 254 archive, [báo cáo](plans/reports/benchmark-261227-2030-pied-piper-arm64-max-check-report.md)); bộ test đạt trên một máy big-endian thật.

## 6. Những file còn thua

| File | `drea` | Đối thủ | Ghi chú |
|---|---:|---:|---|
| Go Lucky (MP3) | 907.440 | **885.366** (dx-audio V2) | chưa rõ nguyên nhân |
| tsc.js, block 4 MB | 500.703 | **491.716** (`zpaq -m5`) | với `-b 16` thì 487.674 |
| cat-360p (video) | 414.481 | **412.876** (x264 veryslow) | |
| 54 ảnh JPEG từ Scratch | 2.940.523 | **2.891.474** (`paq8px -8`) | thua 51 ảnh, nhiều nhất ở hình vẽ máy tính ([báo cáo](plans/reports/benchmark-270102-0655-drea-jpeg-pixels-report.md)) |

Hai clip video ảnh trượt đều trong tập phát triển cũng còn thua x264.

## 7. Dữ liệu thật

**Đã biết:** cảm biến đã đo trên 12 bảng thật ([báo cáo](plans/reports/benchmark-261225-2000-pied-piper-real-sensor-data-report.md)), nhưng 8 bảng là điện mặt trời. Video mới có hai clip quay thật, và cả 15 file MP3 độc lập loại MPEG-1 đều do LAME tạo ra.

**Mốc:** có dữ liệu thật, tải lại được, cho mỗi loại. Ai có số đo từ nhà máy, máy rung hay thiết bị y tế chia sẻ được thì đây là đóng góp rất giá trị.

## 8. Cảm biến: tốc độ và phần còn thua

**Đã biết:** từ 26/12/2026, `ts` nén từng cột nhỏ hơn Pcodec mức 8: 17,5% trên 12 bảng gốc và 4,1% trên 9 bảng giữ riêng để kiểm ([báo cáo](plans/reports/benchmark-261226-0400-pied-piper-ts-grid-report.md)). Cả bảng trong một file, có đoán chéo giữa các cột, thì nhỏ hơn 29,7% và 5,1% ([báo cáo](plans/reports/benchmark-261226-1500-pied-piper-ts-join-report.md)). Nó giải chậm hơn khoảng 15 lần, thua ở hai bảng (nso-mast-20hz +0,6%, wearable-bvp +10,7%), và bỏ sót một bảng khi dò số cột (pv2107-meter, +7,1%). Dò số cột khi các cột cùng loại nằm cạnh nhau đã sửa phần lớn, còn sót vài bảng, mất 1–3% ([báo cáo](plans/reports/benchmark-261227-0610-pied-piper-ts-columns-report.md)). Số đọc thô ghi qua float32 rồi in thành chữ thì đã tìm được bước, nhưng kiểu dữ liệu này hiếm, xem "Đã xong". Còn mở: số trung bình theo giờ, làm tròn theo số chữ số có nghĩa, gần như không có bước đều nên chưa nhỏ thêm được.

**Mốc:** không thua Pcodec mức 8 ở bảng nào, đo trên dữ liệu chưa dùng để chỉnh. Mốc xa hơn là OpenZL có huấn luyện: nay lớn hơn `ts` 14,8% trên 10 bảng nó chạy được, nhưng vẫn nhỏ hơn ở pv2105-inverter và pv2107-meter (với `-x` thì chỉ còn ở pv2105-inverter), và giải nhanh hơn nhiều. Cách làm: [ba giai đoạn; xong giai đoạn 1 và 2, giai đoạn 2 trượt một mốc, giai đoạn 3 đã thử và bỏ](plans/plan-261225-ts-three-stages.md).

## 9. Việc nhỏ hơn

- `vid`: bù chuyển động một phần tư pixel, khối nhỏ hơn 16×16
- `ts`: đường riêng cho cột timestamp int64
- Bindings Python

## 10. Trọng số mô hình

**Đã biết:** từ 29/12/2026, file safetensors chứa trọng số bfloat16 được nhận ra và nén riêng, theo hai cách. Trên sáu mô hình thuộc năm họ (21,3 GB), bản thường giảm 34,39%, nén trong 8,2 giây và giải trong 8,5 giây trên 18 luồng; `-x` giảm 34,45% và mất khoảng 30 giây mỗi chiều; ZipNN giảm 33,46% trong 12,6 và 9,1 giây, hoặc 8,9 và 4,9 giây lúc máy rảnh hơn ([báo cáo](plans/reports/benchmark-270101-0025-drea-bf16-six-models-row-column-zipnn-report.md)). Trên Qwen2.5-1.5B-Instruct, 3,09 GB, đường `lz` cũ giảm 29,88% trong 93 giây và `xz -9` giảm 29,81% ([báo cáo](plans/reports/benchmark-261229-0251-drea-bf16-weights-codec-report.md)). Mới đo trên một máy. Mức giảm đã gần trần: dấu và phần lẻ của trọng số gần như ngẫu nhiên.

**Mốc:** archive trùng từng byte trên các máy của CI; mô hình không phải mô hình ngôn ngữ; kiểu float16; giải nhanh bằng ZipNN ở mô hình nhỏ, nơi CRC-32 đang chiếm 42% thời gian giải.

**Không làm:** chạy mô hình thẳng từ dạng nén. Đã đo ngày 29/12/2026 trên GPU của M5 Pro với bốn mô hình: một dạng nén giữ đúng từng bit sinh chữ nhanh hơn trọng số bfloat16 gốc 32–41%, nhưng bản làm tròn 8 bit có sẵn trong MLX (bộ chạy mô hình của Apple) còn nhanh hơn dạng đó 28–33% và nhẹ hơn 25%, mà gần như không lệch hơn bản gốc ([báo cáo](plans/reports/benchmark-261229-1353-bf16-run-from-compressed-apple-gpu-report.md)).

## Đã xong

- **JPEG nhanh gấp đôi** (02/01/2027): 2,0–2,2 lần cả hai chiều trên máy Intel có AVX2, 18 ảnh, archive không đổi một byte. Chưa đo trên chip ARM ([báo cáo](plans/reports/benchmark-270102-1645-drea-jpeg-speed-report.md)).
- **Mô hình điểm ảnh mới cho JPEG** (02/01/2027): 204 ảnh đo nhỏ đi 1,2–2,6% tuỳ nhóm. Khoảng cách với đối thủ tốt nhất ở 54 ảnh Scratch từ +3,35% xuống +1,70%, ở 129 ảnh Office từ +6,93% xuống +4,18%. Chậm hơn 2,1 lần cả hai chiều; archive cũ vẫn đọc được ([báo cáo](plans/reports/benchmark-270102-0655-drea-jpeg-pixels-report.md)).
- **Dữ liệu kèm theo ảnh JPEG** (01/01/2027): bảng màu trong hồ sơ ICC có mô hình riêng, và có từ điển cho những dòng mà phần mềm nào cũng ghi. 20 hồ sơ in giữ riêng nhỏ đi 51,6%, nhỏ hơn paq8px 21,0%. Trên 132 ảnh từ file Office, phần lớn hơn đối thủ tốt nhất giảm từ 9,0% xuống 6,1%, nhưng khoảng chín phần mười mức giảm đến từ hai ảnh ([báo cáo](plans/reports/benchmark-270101-2357-drea-jpeg-metadata-report.md)).
- **Nén bản tinh chỉnh theo mô hình gốc, `--base`** (01/01/2027): phương pháp 16 và container v4. Bốn bản tinh chỉnh nhỏ đi 55,8–85,8%, so với khoảng 34–36% khi nén riêng; cần giữ file gốc để giải ([số đo](plans/270101-0104-bf16-base/spikes/spike-results.md)).
- **Tra bảng theo hàng và cột cho trọng số bfloat16** (31/12/2026): phương pháp 15 thay phương pháp 14 làm mặc định; archive cũ vẫn đọc được. Trên Qwen2.5-3B-Instruct, 6,17 GB, file nhỏ thêm 1,05%, chỉ còn lớn hơn `-x` 0,12% và nhỏ hơn DXW 6.3 0,72%; nén chậm hơn khoảng 18% ([báo cáo](plans/reports/benchmark-261231-2210-drea-bf16-row-column-default-report.md)).
- **Bảng tính và GIF** (30/12/2026): 28 file Excel giữ riêng nhỏ thêm 13,6%, phần lớn nhờ ba bảng tính lớn; ảnh GIF được mở ra và dựng lại đúng từng byte ([báo cáo](plans/reports/benchmark-261230-1945-drea-excel-gif-report.md)).
- **Đường nhanh cho trọng số bfloat16** (29/12/2026): phương pháp 14, một bộ mã tra bảng, là mặc định; phương pháp 13 chuyển sang `-x`. So với phương pháp 13, nén nhanh hơn 3,5 lần và giải nhanh hơn 5,7 lần, file lớn hơn 0,54% và vẫn nhỏ hơn ZipNN 0,97% ([báo cáo](plans/reports/benchmark-261229-1222-drea-bf16-fast-path-report.md)).
- **Trọng số bfloat16 trong safetensors** (29/12/2026): phương pháp 13 của container v3, tự nhận theo header. Một mô hình 3,09 GB nhỏ đi 34,38% trong khoảng 4 giây, nhỏ hơn bản thử PPW ngày 28/12 0,30%; tensor hằng số, mặt nạ và ma trận thưa trong các file thử không lớn hơn so với `lz` quá 5% ([báo cáo](plans/reports/benchmark-261229-0251-drea-bf16-weights-codec-report.md)).
- **Tăng tốc ảnh chụp** (28/12/2026): mô hình gọn riêng cho ảnh chụp, nén và giải nhanh hơn 2,1–2,8 lần, file gần như không đổi cỡ. Nhận định trước đây rằng phép giải bình phương tối thiểu chiếm gần nửa thời gian là sai; chỗ tốn là bảng ngữ cảnh ([báo cáo](plans/reports/benchmark-261228-2100-pied-piper-png-photo-speed-report.md)).
- **Chọn đúng mức zlib cho ảnh lớn** (28/12/2026): mức đoán được kiểm lại ở nhiều chỗ trong file. Bốn trong 15 ảnh chụp nhỏ đi, cả bộ nhỏ đi 2,5%; định dạng không đổi ([báo cáo](plans/reports/benchmark-261228-1830-pied-piper-png-level-report.md)).
- **Đo ảnh chụp cỡ lớn** (28/12/2026): 15 ảnh PNG 4–12,5 megapixel và 6 ảnh từ RAW, có thời gian và bộ nhớ, so với JPEG XL và WebP. Ảnh từ RAW nhỏ hơn JPEG XL 5,0% ([báo cáo](plans/reports/benchmark-261228-1700-pied-piper-png-photo-report.md)).
- **PNG kèm lớp vẽ của Adobe Fireworks nén nhanh hơn 2,6 lần** (28/12/2026): đoạn lặp dài được chép cả đoạn cho mọi loại file, không riêng file Office. 8 trong 142 ảnh giữ riêng có archive khác trước, đều nhỏ hơn ([báo cáo](plans/reports/benchmark-261228-1330-pied-piper-png-layers-report.md)).
- **PNG nén nhanh hơn, archive không đổi** (28/12/2026): 87 ảnh giữ riêng nén nhanh hơn 1,78 lần, giải 1,36 lần; trùng từng byte với bản trước trên 217 ảnh ([báo cáo](plans/reports/benchmark-261228-1300-pied-piper-png-speed-report.md)).
- **PNG có mô hình riêng cho điểm ảnh** (27/12/2026): 87 ảnh thật giữ riêng nhỏ hơn bản trước 19,5% và nhỏ hơn WebP lossless 28,1%, khôi phục đúng từng byte. File Office có ảnh PNG nhỏ thêm 10,0% ([báo cáo](plans/reports/benchmark-261227-2300-pied-piper-png-report.md)).
- **`make bench-max-check` đạt trên ARM64** (27/12/2026): 254 archive trùng hash với bản công bố, với gcc và clang ([báo cáo](plans/reports/benchmark-261227-2030-pied-piper-arm64-max-check-report.md)).
- **Archive trao đổi được với máy big-endian** (27/12/2026): trước đây hai bên từ chối archive của nhau. Nay trùng từng byte trên 191 file mẫu, đo trên IBM Z giả lập ([báo cáo](plans/reports/test-261227-1930-pied-piper-big-endian-report.md)).
- **Chạy được trên Windows** (27/12/2026): gcc và clang của MSYS2 cho archive trùng từng byte với Linux trên 190 file mẫu; tên có dấu, ghi đè và file 3 GB đều đúng ([báo cáo](plans/reports/test-261227-1600-pied-piper-windows-report.md)).
- **`ts` tìm được bước của số đọc thô đã qua float32** (27/12/2026): hai bảng PVDAQ cùng nguồn nhỏ đi 48,8% và 53,9%. Hiếm gặp: trên 23 bảng OpenAQ tải riêng để kiểm chỉ một bảng nhỏ đi (2,5%), 22 bảng không đổi. Định dạng có thêm hai cờ, `pp` cũ báo lỗi khi gặp ([báo cáo](plans/reports/benchmark-261227-0830-pied-piper-ts-float-report.md)).
- **`ts` nhận đúng số cột khi các cột cùng loại nằm cạnh nhau** (27/12/2026): trên 66 bảng và cột đơn thật, 9 bảng nhỏ đi 3,7–22,7%, không bảng nào to ra. Các bảng đó nén và giải chậm hơn vì nay mới thật sự được nén theo cột ([báo cáo](plans/reports/benchmark-261227-0610-pied-piper-ts-columns-report.md)).
- **gcc trên ARM Linux nhanh thêm khoảng 1,5 lần ở `-x`, `mp3` và `jpg`** (27/12/2026): 1,62 lần khi nén, 1,52 lần khi giải trên Neoverse N2, archive không đổi một byte ([báo cáo](plans/reports/benchmark-261227-1130-pied-piper-arm-macos-speed-report.md)).
- **`ts` nén bảng nhiều cột nhanh thêm khoảng 1,2 lần** (27/12/2026): 57 → 69 MB/s một luồng trên 12 bảng gốc, bảng 48–160 cột được 1,4–1,7 lần, cỡ gần như giữ nguyên. Bảng ít cột không được gì ([báo cáo](plans/reports/benchmark-261227-0400-pied-piper-ts-speed-3-report.md)).
- **`ts` nén bảng nhanh thêm 1,5 lần** (27/12/2026): 30,5 → 47,3 MB/s một luồng trên 12 bảng gốc, archive gần như giống hệt từng byte ([báo cáo](plans/reports/benchmark-261227-0245-pied-piper-ts-speed-2-report.md)).
- **Giải `-x` của bảng cảm biến nhanh gấp 3** (27/12/2026): 2,4 → 7,1 MB/s với 4 luồng trên 12 bảng gốc, archive không đổi một byte. Với một luồng chỉ khoảng 1,3 lần. Còn mở: một luồng bị chặn bởi thời gian chờ bộ nhớ, muốn nhanh hơn nữa phải đổi định dạng ([báo cáo](plans/reports/benchmark-261227-0030-pied-piper-ts-x-restore-report.md)).
- **`-x` trộn ngữ cảnh trên lưới của cột** (26/12/2026): bảng cảm biến nhỏ thêm 4,3% trên 12 bảng gốc và 1,2% trên 9 bảng giữ riêng để kiểm. Đổi lại, giải `-x` chậm đi một phần ba tính chung, và có bảng chậm hơn 20 lần ([báo cáo](plans/reports/benchmark-261226-2330-pied-piper-ts-mix-report.md)).
- **`ts` nén bảng nhanh hơn** (26/12/2026): 20,4 → 30,4 MB/s một luồng trên 12 bảng cảm biến thật, cỡ giữ nguyên ([báo cáo](plans/reports/benchmark-261226-1900-pied-piper-ts-speed-report.md)).
- **`-x` không còn thua chế độ thường ở `ts`** (26/12/2026): cột dài được thử thêm cách chia đoạn; 12 bảng cảm biến với `-x` nhỏ thêm 0,67% ([báo cáo](plans/reports/benchmark-261226-1700-pied-piper-ts-parts-report.md)).
- **`ts` đoán chéo giữa các cột** (26/12/2026): 12 bảng cảm biến thật nhỏ thêm 14,8%. Trượt mốc trên tập kiểm (1,0%, đòi 2%), giữ lại theo quyết định của chủ dự án. Còn mở: nén 12 bảng này còn chậm hơn trước khoảng một phần ba ([báo cáo](plans/reports/benchmark-261226-1500-pied-piper-ts-join-report.md)).
- **`ts` tách bảng ra cột** (26/12/2026): file gộp cả bảng nhỏ đi 2,6 lần trên 12 bảng cảm biến thật, bằng nén từng cột ([báo cáo](plans/reports/benchmark-261226-0600-pied-piper-ts-table-report.md)).
- **`ts` tìm lưới của cột** (26/12/2026): nhỏ hơn trước 28% trên 12 bảng cảm biến thật, và từ thua Pcodec thành nhỏ hơn nó ([báo cáo](plans/reports/benchmark-261226-0400-pied-piper-ts-grid-report.md)).
- **CSV theo cột** (25/12/2026): `-x` nhỏ hơn trước 31% trên 9 file cảm biến thật, 238 MB, và nhỏ hơn `xz` 53% ([báo cáo](plans/reports/benchmark-261225-2100-pied-piper-csv-codec-report.md)). Còn mở: tốc độ, hiện 0,2–1 MB/s.
- **JPEG** (25/12/2026): giảm 22,19% trên 54 ảnh của mốc, Lepton 18,30%. Tốc độ 0,21 MB/s, Lepton 8 MB/s.

## Đã thử và bỏ

Trước khi bắt đầu, xin xem [docs/drea-compressor.md](docs/drea-compressor.md) và mục 8 của [báo cáo gần nhất](plans/reports/benchmark-261225-1130-pied-piper-context-mixing-mp3-verify-report.md). Nhiều ý tưởng nghe hợp lý đã được đo và không có lãi.

- **SSM siêu nhỏ trong `-x`** (26/12/2026): chỉ thêm khoảng 0,2% trên tập dữ liệu dùng để chỉnh, mốc là 2%, và chỉ hoà với các bộ đoán thông thường cùng chi phí ([báo cáo](plans/reports/research-261226-2200-pied-piper-ts-ssm-report.md)).
