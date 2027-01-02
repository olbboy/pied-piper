# Công trình đã có, và `drea` được nhận điều gì là mới

Ngày 02/01/2027. Một phiên phụ tìm và đọc nguồn; phiên chính tự mở lại các nguồn đánh dấu ✔.

Từ dùng trong báo cáo: **deflate** là lớp nén bên trong zip, docx và PNG. **Dựng lại** là từ nội dung đã bung, tạo lại đúng từng byte luồng nén gốc. **Mồi** là cho bộ nén đọc trước một đoạn mẫu.

## Kết luận

**Ý tưởng chung không mới.** Mở lớp nén bên trong, khôi phục đúng từng byte rồi nén lại đã có ở precomp, preflate, paq8px và nhiều công cụ khác. Bài nên là bài về hệ thống và phép đo. Chỉ hai điểm chưa thấy ai làm trong lần tìm này.

| Phần của `drea` | Gần nhất đã có | Được viết thế nào |
|---|---|---|
| Dựng lại deflate bằng cách chạy lại phép tìm, chỉ ghi chỗ khác | preflate [1], preflate-rs [2] ✔ | Đã biết |
| Dựng lại file của 7-Zip, Zopfli bằng đường ngắn nhất, lấy giá từ bảng mã của chính khối đó | grittibanzli [3]; PZA [4] ✔ chạy lại Zopfli tới 64 KiB, 7-Zip thì dự đoán rồi sửa | **Chưa thấy** |
| Hiểu ô và cột trong bảng tính Excel | paq8px v218 đoán theo ô phía trên và xu hướng số [5] ✔, nhưng cho văn bản chia dòng, chia cột | **Chưa thấy cho Excel**; ý đoán số đã biết |
| Mồi bằng khuôn mẫu Office | từ điển của Brotli, zstd; paq8px có mồi tiếng Anh [6] | Biến thể |
| Bảng màu in đoán từ ô kề | bằng sáng chế US8294953 [7], Balaji và cộng sự 2007 [8] | Biến thể |
| Mở GIF, ghi lại thói quen bộ nén | paq8px [9], PAIA [10] ✔ | Đã biết |
| Chỉ dùng số nguyên để mọi máy ra cùng kết quả | Lepton [11] | Đã biết |

## Hai đối thủ mới

Đã đo trong ngày: `drea` nhỏ hơn cả hai ([kết quả](benchmark-270102-0520-drea-paper-evidence-report.md)). Phần dưới là những gì tác giả của chúng công bố.

- **PZA** (tháng 12/2026) [4] ✔: nén lại zip, docx, gzip, PDF; mở cả ảnh JPEG và PNG bên trong. Mô hình là `-m5` của zpaq. Tác giả ghi là rất chậm. Chưa có bản chạy sẵn cho macOS.
- **PAIA** (tháng 11/2026) [10] ✔: nén lại GIF. Tác giả công bố còn 44,74% trên 39 ảnh, paq8px v217 còn 48,68%. Nếu đúng thì PAIA, không phải paq8px, là đối thủ mạnh nhất về GIF. Có bản cho Mac.

Cùng tác giả có PDA cho file Office, nhưng README ghi là chưa nén được gì.

## Giới hạn của lần rà

- Chưa xem diễn đàn encode.su, nơi người làm loại công cụ này hay trao đổi. Vì vậy chỉ được viết "chúng tôi không tìm thấy", không được viết "đầu tiên".
- Chưa đọc mã của PZA và preflate-rs, chỉ đọc tài liệu.
- Chưa đọc phần yêu cầu bảo hộ của US8294953. Nếu dùng `drea` để kinh doanh thì cần người am hiểu pháp lý xem.
- Nội dung XMill, XMLPPM, SCMPPM, XWRT mới kiểm tên bài, chưa đọc bài.

## Nguồn

1. D. Steinke, preflate. https://github.com/deus-libri/preflate
2. Microsoft, preflate-rs. https://github.com/microsoft/preflate-rs
3. Google, Grittibanzli, 2018. https://github.com/google/grittibanzli
4. PZA: packZIP Algorithm. https://github.com/YadeWira/PZA
5. paq8px, TableModel. https://github.com/hxim/paq8px/blob/master/src/model/TableModel.cpp
6. RFC 7932, RFC 8878; paq8px. https://github.com/hxim/paq8px
7. US8294953, 2012. https://patents.google.com/patent/US8294953
8. A. Balaji S.R., G. Sharma, M. Q. Shaw, R. Guay, Hierarchical Compression of Color Look Up Tables, CIC 15, 2007. https://hajim.rochester.edu/ece/sites/gsharma/papers/AravindhCLUTCompressCIC07.pdf
9. paq8px, gif.hpp. https://github.com/hxim/paq8px/blob/master/src/filter/gif.hpp
10. PAIA. https://github.com/YadeWira/PAIA
11. D. R. Horn và cộng sự, Lepton, NSDI 2017. https://www.usenix.org/conference/nsdi17/technical-sessions/presentation/horn
12. Precomp. https://github.com/schnaader/precomp-cpp
13. H. Liefke, D. Suciu, XMill, SIGMOD 2000. https://doi.org/10.1145/342009.335405 (chưa đọc nội dung)
14. J. Cheney, XMLPPM, DCC 2001. https://doi.org/10.1109/dcc.2001.917147 (chưa đọc nội dung)
