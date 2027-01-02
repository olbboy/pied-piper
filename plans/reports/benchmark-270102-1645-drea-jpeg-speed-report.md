# JPEG: nhanh gấp đôi, archive không đổi

Ngày 02/01/2027. Nhánh `claude/magical-pascal-uiaixc`, so với `main` @ `d2b1310`.

## Kết luận

**Trên máy Intel có AVX2, nén và giải JPEG nhanh hơn 2,0–2,2 lần, và archive giống bản cũ từng byte.** Mức này bù lại phần chậm đi khi thêm [mô hình điểm ảnh mới](benchmark-270102-0655-drea-jpeg-pixels-report.md).

**Chưa đo trên máy ARM, kể cả Mac chip Apple.** Các lệnh AVX2 không có ở đó, nên đừng suy con số trên sang Mac. Trên máy Intel, khi tắt phần AVX2 chọn lúc chạy, bản clang nhanh hơn 1,35 lần.

## Số đo

18 ảnh chọn ngẫu nhiên trong 72 ảnh Scratch và endless-sky, 1.505.791 byte. Mỗi ảnh ba lượt, các bản xen kẽ nhau, lấy lượt nhanh nhất. Thời gian là thời gian CPU của cả lệnh, một luồng, không tính bước kiểm lại. Máy ảo Intel Xeon 2,1 GHz, gcc 13.3 và clang 18.1, `-O2`.

| Bản dựng | Nén, trước | Nén, nay | Giải, trước | Giải, nay | Nhanh hơn (nén / giải) |
|---|---:|---:|---:|---:|---:|
| gcc | 0,071 MB/s | 0,155 MB/s | 0,070 MB/s | 0,155 MB/s | 2,19 / 2,21 lần |
| clang | 0,086 MB/s | 0,171 MB/s | 0,085 MB/s | 0,168 MB/s | 2,00 / 1,98 lần |
| clang, tắt AVX2 (`DREA_PLAIN=1`) | 0,086 MB/s | 0,115 MB/s | 0,085 MB/s | 0,114 MB/s | 1,35 / 1,34 lần |

Từng ảnh, khi nén: gcc nhanh hơn 1,72–2,67 lần, clang 1,82–2,20 lần. Không ảnh nào chậm đi. Ví dụ, `room2.jpg` từ 0,63 xuống 0,28 giây với gcc.

Bộ nhớ tăng khoảng 9 MB mỗi lần chạy; ảnh tốn nhất trong nhóm từ 142 lên 151 MB (gcc).

## Đã làm gì

1. **Tìm chỗ giống** chiếm khoảng 27% thời gian ở ảnh `building-fireproof.jpg`. Nay việc so viền dùng lệnh tính tổng sai khác có sẵn của bộ xử lý (SSE2, NEON), và với AVX2 thì so tám chỗ một lúc.
2. **Đoán và học từng bit** làm theo nhóm tám đầu vào. Trước đây số đầu vào là 45, nên luôn còn phần lẻ phải tính từng cái. Nay đệm số 0 cho đủ 48; đầu vào bằng 0 không đổi tổng, cũng không đổi trọng số.
3. **Bớt chờ bộ nhớ.** Ước lượng và lịch sử của một ngữ cảnh nằm cạnh nhau. Dòng của bảng lớn bắt đầu đúng đầu dòng cache. Ô sắp cần được gọi trước.
4. **Bớt tính lại.** Phép khớp tuyến tính không tính hai lần cùng một dự đoán. Biến đổi ngược bỏ qua hệ số 0.

Mã nằm ở `src/codec_jpg2.c`, `src/cm_ols.h` và `src/jpg_dct.c`.

## Đã thử mà không đáng

Chênh lệch đều trong mức nhiễu, khoảng 1–2%, nên bỏ:

- xin trang nhớ lớn cho bảng trọng số;
- gọi trước trọng số;
- xếp bảng lịch sử theo lịch sử thay vì theo ngữ cảnh;
- chấm trước những chỗ mà khối bên cạnh đã chọn, để loại chỗ khác sớm hơn.

## Kiểm tra

- **72 ảnh:** archive của gcc và clang trùng từng byte với bản cũ. Archive cũ giải ra đúng ảnh gốc, có và không có AVX2. Kích thước khớp cả 72 dòng trong [số đã công bố](benchmark-270102-drea-jpeg-pixels.csv).
- **ARM64 giả lập** (gcc và clang, 5 ảnh) và **big-endian giả lập** (3 ảnh): archive trùng từng byte.
- Tám bộ thử của `make test` đạt, trên bản thường và trên bản gcc có bộ dò lỗi bộ nhớ. `test-fuzz` đạt.
- `tests/ols.c` nay so cả phép cộng mô-men bản AVX2 với bản C.

## Giới hạn

- Chưa chạy `make fuzz` (libFuzzer) và chưa thử bản 32 bit, Windows, macOS.
- Chưa đo 132 ảnh lấy từ file Office, vì chúng không có trên máy này.

Số từng ảnh: [CSV](benchmark-270102-drea-jpeg-speed.csv).
