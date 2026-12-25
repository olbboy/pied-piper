# pied-piper

Bộ nén lossless block-parallel viết bằng C99 thuần — không phụ thuộc thư viện ngoài, khoảng 7.400 dòng. Bốn codec chuyên biệt trong một CLI `pp`: chuỗi thời gian float64, byte tổng quát, video raw planar, và MP3. Thêm `-x` khi cần file nhỏ nhất và chấp nhận chậm.

```bash
make            # build ./pp
make test       # 85 test round-trip, bit-exact, có cả archive bị phá
make test-fuzz  # phá bộ giải dưới ASan + UBSan
make demo       # benchmark trọn gói vs gzip / zstd / lz4
make demo-video # vs FFV1 và x264 -qp 0, cần ffmpeg
make bench-max-check  # tải corpus, nén lại, so hash với bản đã công bố
```

```bash
pp c data.f64 out.pp      # nén; Y4M và MP3 nhận theo nội dung, .f64 theo tên
pp d out.pp data.f64      # giải nén
pp c -x data.bin out.pp   # nhỏ nhất có thể, chậm cả hai chiều
pp c song.mp3 out.pp      # khôi phục đúng từng byte
pp t out.pp               # kiểm archive, không ghi gì
pp v out.pp data.bin      # so archive với bản gốc
pp c -k vid clip.y4m out.pp
pp c -g 1920x1080 raw.yuv out.pp
```

## Middle-out nghĩa là gì ở đây

Mỗi block được nén với **zero context** từ block bên cạnh. Đổi lại ba thứ đo được:

- **Thông lượng theo lõi.** 64 MB telemetry: 792 MB/s một luồng, 6,4–7,3 GB/s ở 16 luồng. Output determinist theo mọi số luồng.
- **Random access.** Giải nén một block bất kỳ không cần block trước nó. Bảng size trong container chính là chỉ mục.
- **RAM hằng số.** File 4 GB nén hết 36 MB RSS, y như file 64 MB. `make test-heavy` giữ bất biến đó bằng trần RSS 500 MB.

Cái giá: không match xuyên block, nên dữ liệu dư thừa tầm rất xa mất một phần ratio. Đánh đổi có chủ ý.

## Chế độ tỷ lệ cao

Trộn khoảng 20 dự đoán cho mỗi bit thay vì chọn một. Tổng dung lượng tiết kiệm được, block 4 MB:

| Dữ liệu | `pp` thường | `pp` tốt nhất | Đối thủ mạnh nhất đã đo |
|---|---:|---:|---:|
| MP3 độc lập, 15 file | 0,68% | **18,05%** | 15,21% (dx-audio V2) |
| MP3 của dx-audio, 10 file | 10,29% | **28,24%** | 26,78% (dx-audio V2) |
| Byte tổng quát, 6 file | 73,03% | **81,80%** | 80,98% (`zpaq -m5`) |
| Video quay thật, 2 clip | 85,49% | **90,87%** | 89,64% (x264 veryslow, lossless) |
| Telemetry tổng hợp, 8 file | 89,72% | **90,54%** | 86,51% (`xz -9e`) |

**Cái giá:** 0,13–0,9 MB/s mỗi luồng (telemetry 1,6–6 MB/s), giải nén chậm gần như nén, và khoảng 80–155 MB RAM cho một luồng. Hợp với lưu trữ lâu dài, không hợp với dữ liệu nóng. Không phải file nào cũng thắng: V2 còn hơn 2,5% ở một bài nhạc, `zpaq` hơn ở một file lớn, x264 hơn sát nút ở một clip. Chế độ này đọc lại archive từ đĩa và so với bản gốc trước khi báo thành công.

Cơ chế ở [docs/max-mode.md](docs/max-mode.md), số đo từng file và kết quả âm ở [báo cáo](plans/reports/benchmark-261225-1130-pied-piper-context-mixing-mp3-verify-report.md).

> **Nếu bạn có archive `ts` tạo trước ngày 25/12/2026, hãy chạy `pp t` trên chúng khi còn giữ file gốc.** Bản cũ có thể ghi archive không giải được khi cột timestamp micro giây ngắt từ 6 giờ trở lên (mili giây: khoảng 250 ngày). CRC chặn dữ liệu sai, nhưng không cứu được archive hỏng.

## Số đo của chế độ thường, kèm ranh giới thật

Telemetry (codec `ts`) là chỗ mạnh nhất — cảm biến đứng yên 2034x so với 546x của gzip, SoC pin 150x so với 28x.

Video raw (codec `vid`), 640×480 yuv420p:

| Nội dung | pp -k vid | FFV1 | x264 -qp 0 |
|---|---:|---:|---:|
| Cảnh tĩnh, vùng chuyển động nhỏ | 252.21x | 126.10x | **320.96x** |
| Chi tiết dày kiểu ảnh chụp | **4.36x** | 3.64x | **5.32x** |
| Chi tiết + nhiễu cảm biến | 1.54x | 1.54x | 1.53x |

Hơn FFV1 gấp đôi trên cảnh tĩnh và 20% trên ảnh chụp, chạy nhanh hơn ở mọi lớp. **x264 -qp 0 vẫn dẫn** trên hai lớp còn lại, và cho lưu trữ footage photographic thì FFV1 hoặc x264 vẫn là công cụ đúng.

Trên dữ liệu đã nén sẵn (mp4, zip, jpeg), pp cho ~1.00x, như mọi bộ nén tổng quát. Đó là **giới hạn của cách tiếp cận tổng quát, không phải của dữ liệu**: bộ nén hiểu định dạng vẫn lấy thêm được. MP3 là định dạng duy nhất pp đã làm theo cách đó. JPEG thì chưa: đo trên cùng file, Lepton giảm 18,3% còn pp 2,9%. Số đo ở [báo cáo kiểm định dx-audio](plans/reports/benchmark-261225-0906-pied-piper-dx-audio-independent-audit-report.md).

## Vì sao repo này có nhiều kết quả âm

`docs/pied-piper-compressor.md` là tài liệu đầy đủ, và nó ghi cả những thứ **không** hiệu quả kèm số đo: bộ lọc 6-tap thua bilinear, zigzag residual tệ hơn 0,1%, thêm context làm loãng thống kê, transcode token deflate chỉ đáng 1,010x, và bảng giá range coder thua ước lượng entropy ở quyết định chế độ video.

Ý đồ là để lần thử tiếp theo bắt đầu từ phép đo chứ không từ đầu. `plans/reports/` giữ 16 báo cáo đo theo ngày; đường dẫn trong các báo cáo tháng 8 ghi `tools/pied-piper/` vì dự án khi ấy còn nằm trong một repo khác.

## Corpus

`make corpus` sinh corpus benchmark hoàn toàn tổng hợp, determinist theo seed cố định, có `MANIFEST.json` ghi rõ nguồn gốc từng file. Muốn thêm văn bản thật vào phần codec tổng quát thì trỏ `PP_REAL_DATA_DIR` vào thư mục của bạn — văn xuôi tổng hợp làm đẹp số cho LZ một cách không trung thực.

## Giấy phép

MIT — xem [LICENSE](LICENSE).
