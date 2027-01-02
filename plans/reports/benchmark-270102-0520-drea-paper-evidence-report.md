# Bằng chứng cho bài báo: cùng khuôn mẫu, và từng phần góp bao nhiêu

Ngày 02/01/2027, chip Apple, macOS. `drea` chốt ở commit `1ee610c`. Phần này viết **trước** khi đo.

## Câu hỏi

1. Khi hai bên biết sẵn cùng khuôn mẫu Office, hoặc cùng không biết, `drea` có còn nhỏ hơn paq8px (precomp mở file giúp) không?
2. Mỗi phần của `drea` góp bao nhiêu byte?

## Cách đo

- **File:** 84 file Apache POI giữ riêng và 330 file NapierOne. Với paq8px trên NapierOne: 192 file Office đã có số của nó.
- **Cùng biết:** dán khuôn mẫu của đúng loại file vào trước file cho paq8px, rồi trừ đi cỡ của riêng khuôn đó sau khi nén. Cách này có lợi cho paq8px.
- **Cùng không biết:** `drea` bỏ khuôn mẫu, so với paq8px chạy thường.
- **Từng phần:** dịch lại `drea`, mỗi bản tắt đúng một phần. Mọi file nén rồi giải lại, so từng byte.

## Mốc

| Kết quả trên tổng, ở cả hai bộ file | Được viết trong bài |
|---|---|
| `drea` nhỏ hơn trong cả hai phép so cân bằng | "nhỏ hơn cả khi khuôn mẫu như nhau" |
| chỉ nhỏ hơn ở một phép so, hoặc một bộ | nêu cả hai số, không nói mô hình tốt hơn |
| lớn hơn ở cả hai | nói rõ lợi thế đến từ khuôn mẫu |
| phần nào góp dưới 0,5% trên mọi loại file | không kể là đóng góp về tỷ lệ nén |

---

## Kết quả 1: từng phần góp bao nhiêu

Mỗi ô là tổng cỡ nén **tăng thêm** khi tắt phần đó. Ví dụ, tắt phần hiểu ô và cột thì 100 file Excel của NapierOne to lên 22%. Cả 2.712 lượt nén đều khôi phục đúng.

| Tắt phần | Word POI | Word Napier | Excel POI | Excel Napier | PowerPoint POI | PowerPoint Napier |
|---|---:|---:|---:|---:|---:|---:|
| Khuôn mẫu Office | 6,0% | 1,5% | 10,9% | 3,9% | 1,8% | 2,0% |
| Hiểu XML (gồm cả ô và cột) | 1,4% | 0,8% | 24,9% | 34,3% | 0,7% | 1,1% |
| Riêng ô và cột | 1,2% | 0,6% | 15,8% | 22,0% | 0,4% | 0,6% |
| Mở PNG | 10,0% | 6,7% | 8,5% | 0,1% | 7,9% | 11,4% |
| Mở JPEG | 11,7% | 6,9% | 7,7% | 0,2% | 27,5% | 20,3% |
| Mở GIF | 13,6% (3 file) | 0,2% | 0% | 0,0% | 0% | 0% |
| Đường ngắn nhất (7-Zip, Zopfli) | 0,0% | 0,0% | 0% | 0% | 0,0% | 0,0% |

Riêng 100 ảnh GIF của NapierOne: tắt phần mở GIF thì to lên 72,7%.

**Đường ngắn nhất không giúp gì trên file Office**, vì file Office hiếm khi do 7-Zip hay Zopfli tạo ra. Thấy vậy tôi đo **thêm** trên PNG, việc này không có trong kế hoạch ban đầu:

| Bộ PNG | Số ảnh | Tắt thì tăng | Số ảnh bị ảnh hưởng | Riêng các ảnh đó tăng |
|---|---:|---:|---:|---:|
| `hold` | 87 | 5,4% | 29 | 11,5% |
| `other` | 55 | 1,9% | 8 | 20,6% |

Không ảnh nào nhỏ đi khi tắt. Theo mốc, phần này được kể là đóng góp cho PNG, không phải cho Office.

Dòng "riêng ô và cột" tắt kèm một phần nhỏ: bỏ bước tìm hàng dài cố định trong XML. Hai việc này chưa tách riêng.

## Kết quả 2: cả hai bên cùng không biết khuôn mẫu

| Bộ file | Loại | Số file | paq8px | `drea` bỏ khuôn mẫu | So với paq8px | `drea` nhỏ hơn ở |
|---|---|---:|---:|---:|---:|---:|
| POI | Word | 30 | 1.552.026 | 1.422.197 | −8,4% | 8 file |
| POI | Excel | 28 | 547.920 | 574.306 | **+4,8%** | 7 file |
| POI | PowerPoint | 26 | 4.769.726 | 4.271.595 | −10,4% | 9 file |
| POI | Cả ba | 84 | 6.869.672 | 6.268.098 | −8,8% | 24 file |
| NapierOne | Word | 87 | 3.443.577 | 3.518.539 | **+2,2%** | 25 file |
| NapierOne | Excel, một trong năm bảng gần trùng | 74 | 1.377.667 | 1.002.149 | −27,3% | 30 file |
| NapierOne | PowerPoint | 29 | 4.390.344 | 4.203.813 | −4,2% | 12 file |
| NapierOne | Cả ba, một trong năm | 190 | 9.211.588 | 8.724.501 | −5,3% | 67 file |

**Tổng thì `drea` nhỏ hơn, nhưng phần lớn file thì không.** Bỏ khuôn mẫu, `drea` chỉ nhỏ hơn ở 91 trong 274 file. Tổng thắng nhờ các file lớn có bảng số và ảnh; ở file nhỏ, lợi thế đến từ khuôn mẫu.

## Kết quả 3: paq8px có cùng khuôn mẫu

| Bộ file | Loại | Số file | paq8px có khuôn mẫu | `drea` | So với paq8px | `drea` nhỏ hơn ở |
|---|---|---:|---:|---:|---:|---:|
| POI | Word | 30 | 1.486.648 | 1.341.224 | −9,8% | 17 file |
| POI | Excel | 28 | 501.603 | 518.079 | **+3,3%** | 7 file |
| POI | PowerPoint | 26 | 4.705.816 | 4.197.465 | −10,8% | 13 file |
| POI | Cả ba | 84 | 6.694.067 | 6.056.768 | −9,5% | 37 file |
| NapierOne | Word | 87 | 3.231.406 | 3.261.238 | **+0,9%** | 39 file |
| NapierOne | Excel, một trong năm | 74 | 1.249.313 | 847.543 | −32,2% | 49 file |
| NapierOne | PowerPoint | 29 | 4.313.105 | 4.116.051 | −4,6% | 12 file |
| NapierOne | Cả ba, một trong năm | 190 | 8.793.824 | 8.224.832 | −6,5% | 100 file |

Theo mốc: `drea` nhỏ hơn trên tổng trong cả hai phép so cân bằng, ở cả hai bộ file. Câu được viết là "nhỏ hơn **trên tổng**, kể cả khi khuôn mẫu như nhau". Phải nói kèm rằng nó chỉ nhỏ hơn ở đúng một nửa số file (137 trong 274), và thua ở hai nhóm in đậm.

**Một lỗi đã sửa giữa chừng.** Precomp có hai cách chạy, khác nhau ở chỗ có mở PNG hay không. Lúc đầu tôi chỉ chạy một cách, nên `drea` trông như nhỏ hơn 18,3% và 15,1%. Số ở trên đã lấy cách tốt hơn cho từng file, như phép so chính.

Số từng file: [từng phần](benchmark-270102-drea-ablation.csv), [cùng khuôn mẫu](benchmark-270102-drea-same-dictionary.csv).

## Câu hỏi còn mở

- PZA, PAIA và mô hình JPEG mới: đã đo ở "Lần đo 2" bên dưới.

---

## Lần đo 2: PZA, PAIA và `drea` mới nhất

Viết trước khi đo cả bộ, ngày 02/01/2027, sau khi chạy thử ba file để biết công cụ hoạt động.

- **PZA 0.4.0**, mức mạnh nhất `--best`, trên đủ 84 + 230 file Office. Chạy trong Docker (Ubuntu 24.04, ARM), không có mạng.
- **PAIA 0.2.0** bản macOS, trên đủ 100 ảnh GIF.
- **`drea`** dịch lại từ `main` @ `2e0a546`, có mô hình JPEG mới. Đo lại cả phần "từng phần góp bao nhiêu". Từ đây mọi số của `drea` trong bài lấy từ bản này.
- Mọi file của cả ba công cụ đều giải ra và so từng byte.

| Kết quả | Được viết trong bài |
|---|---|
| PZA hoặc PAIA nhỏ hơn paq8px trên tổng của một loại file | công cụ đó thành đối thủ chính của loại ấy, và câu kết luận tính theo nó |
| `drea` lớn hơn PZA trên tổng Office | bỏ câu "nhỏ nhất trong các công cụ đã đo" |
| ngược lại | ghi cả hai vào bảng, đối thủ chính vẫn là paq8px |

### Kết quả

**`drea` nhỏ hơn PZA và PAIA, còn paq8px vẫn là đối thủ chính.** Mọi file của PZA (314), PAIA (100) và `drea` (2.996 lượt) đều khôi phục đúng.

| Đối thủ | Bộ file | Số file | `drea` so với đối thủ | `drea` nhỏ hơn ở |
|---|---|---:|---:|---:|
| PZA `--best` | Office POI | 84 | −26,5% | 84 file |
| PZA `--best` | Office NapierOne, một trong năm bảng gần trùng | 226 | −24,9% | 224 file |
| PAIA | GIF NapierOne | 100 | −4,9% | 100 ảnh |

Trên 15 ảnh GIF có số của cả ba: paq8px 5.334.906 byte, `drea` 5.652.367, PAIA 5.931.855. PAIA nén nhanh hơn `drea` khoảng 4 lần.

**Mô hình JPEG mới nới rộng khoảng cách với paq8px trên file Office**, đổi lại `drea` chậm hơn một chút (nhanh hơn paq8px khoảng 80 lần ở file giữa bảng, trước là 100).

| 274 file Office, so với paq8px | `1ee610c` | `2e0a546` |
|---|---:|---:|
| Dùng như bình thường | −11,2%, 225 file | −13,2%, 237 file |
| Cả hai không có khuôn mẫu | −6,8%, 91 file | −8,8%, 96 file |
| Cả hai có khuôn mẫu | −7,8%, 137 file | −9,9%, 145 file |

Khi cả hai có khuôn mẫu, chỉ còn Excel của POI lớn hơn (+0,7%). Khi cả hai không có, cũng chỉ nhóm này lớn hơn (+2,5%); Word của NapierOne ngang nhau (−0,1%).

Phần "từng phần góp bao nhiêu" gần như không đổi, trừ JPEG góp nhiều hơn (PowerPoint: 30,9% và 23,6%). Một lần chạy của `drea` diễn ra cùng lúc với PZA, nên thời gian của nó có thể cao hơn thực tế.

Số từng file: [đối thủ mới](benchmark-270102-drea-pza-paia.csv), [từng phần, bản mới](benchmark-270102-drea-ablation-2e0a546.csv).
