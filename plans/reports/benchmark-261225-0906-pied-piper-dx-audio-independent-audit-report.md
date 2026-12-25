# Kiểm định độc lập dx-audio, và nó nói gì về các giả định của pied-piper

Ngày: 2026-12-25 · Đối tượng: `nclamvn/dx-audio` @ `72e1768` · Máy: Linux x86-64, 4 vCPU, g++ 13.3, clang 18.1

## Kết luận trước

1. **Số công bố của dx-audio là thật.** Tải đúng 10 file gốc, chạy lại 30 phép đo: 30/30 khôi phục khớp từng byte, 30/30 trùng kích thước, 30/30 trùng SHA-256 của luồng nén.
2. **26,78% không phải mức nên kỳ vọng.** Trên 15 file MP3 khác, V2 giảm **15,21%**. Phần vượt packMP3 là 3,25% (tác giả: 4,46%).
3. **V2 có lỗi tràn bộ nhớ, dính ngay 2 trong 10 file benchmark.** Build bằng clang thì crash. Archive Glowsphere tạo bằng bản g++ mặc định không giải được bằng bản clang. Vá được mà không đổi định dạng nén, xem mục 3.
4. **Hai giả định của pied-piper cần sửa.** "Dữ liệu đã nén thì ~1.00x là câu trả lời đúng" chỉ đúng với bộ nén tổng quát. "Chỉ có hai cách" để nén lại deflate là sai: có cách thứ ba, đo được lãi 1,17x–2,89x.

## 1. Tái lập số của tác giả

| | Kích thước (byte) | Giảm | Trùng công bố | Nén / giải (MB/s) |
|---|---:|---:|---:|---:|
| MP3 gốc | 25.337.423 | | 10/10 SHA | |
| packMP3 1.0g | 19.419.009 | 23,36% | 10/10 | 2,04 / 2,01 |
| V1 | 18.788.409 | 25,85% | 10/10 | 0,24 / 0,23 |
| V2 | 18.552.563 | 26,78% | 10/10 | 0,16 / 0,15 |

Tốc độ đo khi chạy 4 tiến trình song song trên 4 vCPU, chỉ nên đọc tương đối: V2 chậm hơn packMP3 khoảng 13 lần để lấy thêm 4,46%. Mã C++ upstream trong repo giống hệt packMP3 @ `e61c119`.

## 2. Trên dữ liệu tác giả chưa thấy

21 file MP3 thật lấy từ gói Debian, npm, PyPI và media mẫu của ExoPlayer. **6 file bị từ chối** vì là MPEG-2/2.5 (22,05/24/11,025 kHz); từ chối sạch, không tạo file. 15 file còn lại, 41.373.381 byte, round-trip đúng hết:

| | Giảm trên tổng | Trung bình mỗi bài |
|---|---:|---:|
| `xz -9e` | 0,90% | 1,37% |
| `pp -k lz` | 0,68% | 1,10% |
| packMP3 | 12,36% | 12,85% |
| V1 | 14,68% | 15,33% |
| **V2** | **15,21%** | **15,96%** |

V2 dao động 12,65%–23,25%. Không file nào tới 25%.

Vì sao lệch với 26,78%:

- Glowsphere chiếm 43% dữ liệu của tác giả. Bỏ nó ra V2 còn 22,66%. Tác giả có nêu tỷ trọng này.
- 6/10 file của tác giả không mang chữ ký LAME (28,39%, so với 22,84% ở 4 file có). Cùng một đoạn nhạc ở 128 kbps: LAME cho 11,8%, Shine cho 30,8%. Encoder càng kém thì càng còn nhiều chỗ để nén lại.
- *Go Lucky* có 15,3% bit khung không dùng đến.

**Corpus của tôi cũng lệch:** cả 15 file đều do LAME tạo ra, và là mẫu tiện lấy chứ không ngẫu nhiên. 15% là ước lượng cho MP3 từ LAME, không phải cho mọi MP3.

## 3. Lỗi tràn bộ nhớ trong V2

`v2/mixer.hpp:53` khai báo `leftExtra[576]`, nhưng `p` lên tới 577 (các mảng cùng loại đều là 580). Bị ghi ở `mixer.hpp:63` và ở đoạn mã do `generate.py:32` chèn vào. packMP3 gốc và V1 không báo lỗi sanitizer trên cùng file thử.

| Bản build V2 | Nén Cave Explorer | Nén Glowsphere |
|---|---|---|
| g++ -O3 (mặc định) | trùng công bố | trùng công bố |
| clang++ -O3 (`CXX=clang++ bash make.sh`) | **crash** | **crash** |
| g++ -O3 -march=native -flto | 1.054.849 B thay vì 769.717 | 8.800.745 B thay vì 7.459.861 |
| Chỉ đổi thành `[580]` | trùng công bố | cùng kích thước, **khác SHA** |
| Vá giữ định dạng (dưới đây), g++ và clang | trùng công bố | trùng công bố |

Cơ chế: trong bản g++ mặc định, `matches` nằm ngay sau `leftExtra`, nên hai phần tử tràn ghi đè đầu bộ đệm lịch sử của match predictor. Encoder và decoder cùng hỏng giống nhau nên vẫn lossless. Kiểm chứng: mô phỏng đúng sự ghi đè đó trong bản clang thì ra lại **đúng SHA công bố** của cả hai file.

Hệ quả:

- Lệnh `pack` tự giải thử nên không âm thầm tạo archive hỏng. Rủi ro nằm ở việc **mở lại archive bằng binary khác**: giải Glowsphere bằng bản clang thì crash.
- Chỉ đổi `576` thành `580` thì hết crash, nhưng làm đổi định dạng với một số file: archive Glowsphere cũ không giải được nữa.
- 0/15 file trong corpus độc lập dính lỗi; 2/10 file của tác giả dính, chiếm 48% dung lượng.

### Bản vá giữ nguyên định dạng

Luồng đã công bố phụ thuộc vào sự ghi đè, nên cách vá đúng là biến nó thành hành vi tường minh, thay cho mọi chỗ đọc và ghi `leftExtra`:

```cpp
static inline int getExtra(int p){
 if(p<576)return leftExtra[p];
 const unsigned char *b=matches[0].buffer+2*(p-576);return b[0]|b[1]<<8;
}
static inline void setExtra(int p,int v){
 if(p<576){leftExtra[p]=v;return;}
 unsigned char *b=matches[0].buffer+2*(p-576);b[0]=v&255;b[1]=(v>>8)&255;
}
```

Bản clang -O3 đã vá cho đúng SHA công bố trên **10/10** file, và giải đúng từng byte archive cũ của Glowsphere lẫn Cave Explorer. Bản `-march=native -flto` cũng trùng SHA trên hai file này. ASan và UBSan không báo lỗi nào trên Cave Explorer.

*Đính chính: bản đầu của báo cáo này viết rằng vá lỗi buộc phải đổi magic. Điều đó sai.*

## 4. Độ bền

27 file thử dựng sẵn. Đạt: CBR 64–320, VBR, mono, dual channel, ép M/S, CRC, 32/48 kHz, không bit reservoir, ID3 kèm ảnh, file cụt đầu hoặc cụt đuôi. Từ chối sạch: free-format, hai MP3 nối nhau khác bitrate, rác giữa file, lật 1 bit gây mất đồng bộ.

Đáng chú ý: với một MP3 bị hỏng 50 byte, **packMP3 gốc báo 0 lỗi nhưng khôi phục sai**. DX bắt được nhờ giải thử và SHA-256. Đây là cải tiến thật của DX so với packMP3, dù README không nêu ra so sánh này.

Bộ test của dx-audio (4 test, đều pass) **không chạy codec lần nào**: chỉ kiểm hash mã nguồn, số trong CSV, và dùng mock. Vì vậy lỗi ở mục 3 lọt qua. Tuyên bố "V1/V2 đóng băng trước khi đo" không kiểm chứng được từ git, vì toàn bộ công việc nằm trong một commit.

## 5. Đối chiếu với giả định của pied-piper

| Giả định | Nơi ghi | Kết quả đo | Phán quyết |
|---|---|---|---|
| mp4/zip/jpeg ~1.00x là câu trả lời đúng | `README.md:43`, docs dòng 119 | MP3: `pp` 0,68%, V2 15–27%. JPEG (54 ảnh): `pp` 2,87%, Lepton 18,30% | Đúng với bộ nén tổng quát, **sai nếu hiểu là giới hạn** |
| Dữ liệu đã nén gần như nhiễu | báo cáo research §4.1 | Như trên. Cùng báo cáo đó tự ghi Lepton giảm ~22% JPEG | **Sai**, và tự mâu thuẫn |
| Chỉ có hai cách nén lại deflate, cả hai đều tắc | báo cáo 260814-2331, docs dòng 121–129, `verify-roundtrip.c:10` | Xem bảng dưới | **Sai** |
| zlib không tái tạo được deflate từ encoder khác | báo cáo 260814-2331 | 0/27 với mỗi encoder 7-Zip, libdeflate, Zopfli; 0/34 với pptx | **Đúng** |
| Transcode token deflate chỉ đáng 1,010x | báo cáo 260814-2331 | Không đo lại (archive gốc không có trong repo) | Để ngỏ |
| Thêm context làm loãng thống kê (32 → 96) | docs, phần vid | V2 trộn 20 context và vẫn lãi 3–4% so với packMP3 | Đúng khi **thay** context; không suy rộng sang **trộn** (suy luận, chưa thử trên `vid`) |
| Tiến bộ đến từ chuyên biệt hoá | báo cáo research §5 | dx-audio là thêm một bằng chứng | **Được củng cố** |

### Cách thứ ba cho deflate

Không cần tái tạo đúng encoder. Chỉ cần đoán encoder rồi **lưu phần đoán sai**. Thử bằng `preflate-rs` 0.7.6 (Microsoft), khôi phục khớp từng byte:

| Nguồn | zlib tái tạo đúng | Phần sửa sai / deflate | Lãi ròng (xz) | Lãi ròng (`pp -k lz`) |
|---|---:|---:|---:|---:|
| 7-Zip -mx5 | 0/27 | 12,0% | 1,188x | 1,166x |
| 7-Zip -mx9 | 0/27 | 12,4% | 1,172x | 1,150x |
| Zopfli | 0/27 | 11,9% | 1,175x | 1,154x |
| libdeflate -6 | 0/27 | 4,2% | 1,337x | 1,310x |
| `default.pptx` | 0/34 | 6,3% | 2,891x | 2,828x |
| `default.docx` | 17/17 | 1,6% | 2,572x | 2,276x |
| kotlin-stdlib.jar | 40/40 | 3,4% | 2,075x | 1,667x |
| triplea.jar | 40/40 | 3,2% | 1,765x | 1,565x |

"Lãi ròng" đã cộng phần sửa sai, chưa cộng phần khung zip. Với jar chỉ đo 400 luồng đầu và loại 1 luồng lỗi mỗi file. Nội dung được nén gộp nên có lợi từ trùng lặp giữa các file. Archive docx 7,5 MB ban đầu chưa được thử.

Lập luận cũ hỏng ở câu "phải lưu **cả** token lẫn nội dung": token không phải lưu nguyên, chỉ lưu chỗ khác dự đoán, tức 2–12% thay vì 99%.

## 6. So hai bộ kiểm thử

| | pied-piper | dx-audio |
|---|---|---|
| Test chạy codec thật | 26/26 pass | 0/4 |
| Quét dữ liệu hỏng | Có, 904 byte | Chỉ header, dùng mock |
| ASan + UBSan (tôi chạy) | 0 lỗi | **Tràn bộ nhớ** ở V2 |
| Cùng output giữa g++ -O2/-O0 và clang -O3 | Có, 1 mẫu nhỏ cho mỗi codec | **Không**, ở file dính lỗi |
| Dữ liệu benchmark tải lại và kiểm hash được | Một phần (telemetry tổng hợp; footage thật không kèm) | **Có, đủ 10 file** |
| Số liệu trùng khi người khác chạy lại | Chưa ai thử | **30/30** |

Mỗi bên mạnh đúng chỗ bên kia yếu. Phía pied-piper đã được vá, xem [báo cáo tiếp theo](benchmark-261225-1130-pied-piper-context-mixing-mp3-verify-report.md).

## Câu hỏi chưa giải quyết

1. ~~Có sửa các câu ở `README.md:43`, docs dòng 119–129 và `verify-roundtrip.c:10` không?~~ Đã sửa, cùng chú thích ở `deflate.h`. Số dòng trong báo cáo này trỏ tới bản trước khi sửa (`bc65843`). Các báo cáo tháng 8 giữ nguyên làm bản ghi lịch sử.
2. Có mở lại hướng deflate bằng cách dự đoán + sửa sai không? Nên thử trước trên archive docx 7,5 MB cũ.
3. Báo lỗi `leftExtra` cho tác giả dx-audio: nội dung và bản vá đã soạn, chưa gửi.
