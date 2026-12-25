# Ghi nhận nguồn và lịch sử giấy phép

## Các phiên bản cũ của pied-piper: vẫn theo MIT

Mọi phiên bản tới và gồm commit `2869ba1` (25/12/2026) được phát hành theo giấy phép MIT, bản quyền `Copyright (c) 2026 olbboy`. Toàn văn ở [LICENSES/MIT.txt](LICENSES/MIT.txt).

Quyền đó không bị rút lại. Ai lấy mã từ các phiên bản ấy vẫn dùng được theo MIT, kể cả cho mục đích thương mại, miễn là giữ dòng bản quyền và văn bản MIT. Giấy phép PolyForm Noncommercial 1.0.0 trong [LICENSE](LICENSE) áp dụng cho các phiên bản sau commit đó.

## Mã và dữ liệu của bên thứ ba

| Thành phần | Dùng ở đâu | Nguồn | Giấy phép |
|---|---|---|---|
| Bảng mã Huffman của MP3 | `src/mp3_tables.h` | Giá trị do chuẩn ISO/IEC 11172-3 và 13818-3 quy định. Trích bằng cách duyệt bảng giải mã của [dr_mp3](https://github.com/mackron/dr_libs) (David Reid), bản nằm trong miniaudio 1.73 | Tuỳ chọn public domain (Unlicense) hoặc MIT-0 |

Phần này giữ nguyên điều khoản gốc và không bị giấy phép của pied-piper thu hẹp.

## Thứ chỉ được đem ra so sánh

dx-audio, packMP3 (LGPL), zpaq, xz, zstd, FFV1 và x264 chỉ xuất hiện trong báo cáo đo. Không có mã nào của các dự án này trong repo. Ý tưởng chung và số đo của họ được dẫn nguồn trong `plans/reports/`.

`bench/bench-max.py` tải nhạc, video và gói phần mềm từ nguồn gốc của chúng để đo. Repo chỉ lưu địa chỉ và SHA-256, không phân phối lại các file đó; mỗi file theo giấy phép của tác giả nó.
