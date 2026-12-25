# pied-piper

Bộ nén lossless block-parallel viết bằng C99 thuần — không phụ thuộc thư viện ngoài, khoảng 2.100 dòng. Ba codec chuyên biệt trong một CLI `pp`: chuỗi thời gian float64, byte tổng quát, và video raw planar.

```bash
make            # build ./pp
make test       # 26 test round-trip, bit-exact
make demo       # benchmark trọn gói vs gzip / zstd / lz4
make demo-video # vs FFV1 và x264 -qp 0, cần ffmpeg
```

```bash
pp c data.f64 out.pp      # nén, tự chọn codec theo đuôi file
pp d out.pp data.f64      # giải nén
pp c -k vid clip.y4m out.pp
pp c -g 1920x1080 raw.yuv out.pp
```

## Middle-out nghĩa là gì ở đây

Mỗi block được nén với **zero context** từ block bên cạnh. Đổi lại ba thứ đo được:

- **Thông lượng theo lõi.** 64 MB telemetry: 792 MB/s một luồng, 6,4–7,3 GB/s ở 16 luồng. Output determinist theo mọi số luồng.
- **Random access.** Giải nén một block bất kỳ không cần block trước nó. Bảng size trong container chính là chỉ mục.
- **RAM hằng số.** File 4 GB nén hết 36 MB RSS, y như file 64 MB. `make test-heavy` giữ bất biến đó bằng trần RSS 500 MB.

Cái giá: không match xuyên block, nên dữ liệu dư thừa tầm rất xa mất một phần ratio. Đánh đổi có chủ ý.

## Số đo, kèm ranh giới thật

Telemetry (codec `ts`) là chỗ mạnh nhất — cảm biến đứng yên 2034x so với 546x của gzip, SoC pin 150x so với 28x.

Video raw (codec `vid`), 640×480 yuv420p:

| Nội dung | pp -k vid | FFV1 | x264 -qp 0 |
|---|---:|---:|---:|
| Cảnh tĩnh, vùng chuyển động nhỏ | 252.21x | 126.10x | **320.96x** |
| Chi tiết dày kiểu ảnh chụp | **4.36x** | 3.64x | **5.32x** |
| Chi tiết + nhiễu cảm biến | 1.54x | 1.54x | 1.53x |

Hơn FFV1 gấp đôi trên cảnh tĩnh và 20% trên ảnh chụp, chạy nhanh hơn ở mọi lớp. **x264 -qp 0 vẫn dẫn** trên hai lớp còn lại, và cho lưu trữ footage photographic thì FFV1 hoặc x264 vẫn là công cụ đúng.

Trên dữ liệu đã nén sẵn (mp4, zip, jpeg, mp3), pp cho ~1.00x, như mọi bộ nén tổng quát. Đó là **giới hạn của cách tiếp cận tổng quát, không phải của dữ liệu**: bộ nén hiểu định dạng vẫn lấy thêm được. Đo trên cùng file, JPEG giảm 18,3% với Lepton so với 2,9% của pp, MP3 giảm 15,2% với dx-audio V2 so với 0,7%. pp không có codec nào loại đó. Số đo ở [báo cáo kiểm định dx-audio](plans/reports/benchmark-261225-0906-pied-piper-dx-audio-independent-audit-report.md).

## Vì sao repo này có nhiều kết quả âm

`docs/pied-piper-compressor.md` là tài liệu đầy đủ, và nó ghi cả những thứ **không** hiệu quả kèm số đo: bộ lọc 6-tap thua bilinear, zigzag residual tệ hơn 0,1%, thêm context làm loãng thống kê, transcode token deflate chỉ đáng 1,010x, và bảng giá range coder thua ước lượng entropy ở quyết định chế độ video.

Ý đồ là để lần thử tiếp theo bắt đầu từ phép đo chứ không từ đầu. `plans/reports/` giữ 15 báo cáo đo theo ngày; đường dẫn trong các báo cáo tháng 8 ghi `tools/pied-piper/` vì dự án khi ấy còn nằm trong một repo khác.

## Corpus

`make corpus` sinh corpus benchmark hoàn toàn tổng hợp, determinist theo seed cố định, có `MANIFEST.json` ghi rõ nguồn gốc từng file. Muốn thêm văn bản thật vào phần codec tổng quát thì trỏ `PP_REAL_DATA_DIR` vào thư mục của bạn — văn xuôi tổng hợp làm đẹp số cho LZ một cách không trung thực.

## Giấy phép

MIT — xem [LICENSE](LICENSE).
