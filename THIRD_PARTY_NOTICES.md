# Ghi nhận nguồn và lịch sử giấy phép

## Các phiên bản cũ của pied-piper: vẫn theo MIT

Mọi phiên bản tới và gồm commit `2869ba1` (25/12/2026) được phát hành theo giấy phép MIT, bản quyền `Copyright (c) 2026 olbboy`. Toàn văn ở [LICENSES/MIT.txt](LICENSES/MIT.txt).

Quyền đó không bị rút lại. Ai lấy mã từ các phiên bản ấy vẫn dùng được theo MIT, kể cả cho mục đích thương mại, miễn là giữ dòng bản quyền và văn bản MIT. Giấy phép PolyForm Noncommercial 1.0.0 trong [LICENSE](LICENSE) áp dụng cho các phiên bản sau commit đó.

## Mã và dữ liệu của bên thứ ba

| Thành phần | Dùng ở đâu | Nguồn | Giấy phép |
|---|---|---|---|
| Bảng mã Huffman của MP3 | `src/mp3_tables.h` | Giá trị do chuẩn ISO/IEC 11172-3 và 13818-3 quy định. Trích bằng cách duyệt bảng giải mã của [dr_mp3](https://github.com/mackron/dr_libs) (David Reid), bản nằm trong miniaudio 1.73 | Tuỳ chọn public domain (Unlicense) hoặc MIT-0 |
| Khuôn mẫu XML của file Office | `src/office_dict.h` | Các đoạn trích từ [python-docx](https://github.com/python-openxml/python-docx) 1.2.0, [python-pptx](https://github.com/scanny/python-pptx) 1.0.2, [PptxGenJS](https://github.com/gitbrent/PptxGenJS) 3.12.0, [ExcelJS](https://github.com/exceljs/exceljs) 4.4.0, [docx](https://github.com/dolanmiu/docx) 8.5.0 | [MIT](LICENSES/MIT-office-templates.txt) |
| như trên | như trên | [XlsxWriter](https://github.com/jmcnamara/XlsxWriter) 3.2.0 | [BSD 2-Clause](LICENSES/BSD-2-Clause-XlsxWriter.txt) |
| như trên | như trên | [Apache POI](https://poi.apache.org/) 5.2.5, [docx4j](https://github.com/plutext/docx4j) 11.4.9, [NPOI](https://github.com/nissl-lab/npoi) 2.7.0 | [Apache 2.0](LICENSES/Apache-2.0.txt) |

Các đoạn trích trong `src/office_dict.h` đã được cắt ngắn và xếp lại. Apache POI: "This product includes software developed by The Apache Software Foundation (https://www.apache.org/)."

Phần này giữ nguyên điều khoản gốc và không bị giấy phép của pied-piper thu hẹp.

## Thứ chỉ được đem ra so sánh

dx-audio, packMP3 (LGPL), zpaq, xz, zstd, FFV1 và x264 chỉ xuất hiện trong báo cáo đo. Không có mã nào của các dự án này trong repo. Ý tưởng chung và số đo của họ được dẫn nguồn trong `plans/reports/`.

`bench/bench-max.py` tải nhạc, video và gói phần mềm từ nguồn gốc của chúng để đo. Repo chỉ lưu địa chỉ và SHA-256, không phân phối lại các file đó; mỗi file theo giấy phép của tác giả nó.
