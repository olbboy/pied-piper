# Vá các điểm yếu lộ ra khi đối chiếu với dx-audio

Ngày: 2026-12-25. Tiếp nối [báo cáo kiểm định dx-audio](benchmark-261225-0906-pied-piper-dx-audio-independent-audit-report.md), nơi kết luận "mỗi bên mạnh đúng chỗ bên kia yếu".

## Tóm tắt

| Điểm yếu | Trước | Sau |
|---|---|---|
| MP3, 15 file độc lập | giảm 0,68% | giảm **18,05%** (dx-audio V2: 15,21%) |
| Mỗi quyết định chỉ dùng một context | `lz` thua `xz -9e` 10% | `-x` nhỏ hơn `xz -9e` 26%, nhỏ hơn `zpaq -m5` 4,3% |
| Video | thua x264 lossless | `-x` nhỏ hơn x264 `veryslow -qp 0` 11,8% trên 2 clip quay thật |
| Không tự kiểm sau khi nén | chỉ có CRC khi giải | `pp t`, `pp v`, và `--verify` bật sẵn cho chế độ mới |
| Người khác không kiểm lại được số đo | chỉ telemetry tổng hợp | 47 file có SHA-256 và nguồn, hash của từng archive, lệnh kiểm lại |

Cái giá là tốc độ: chế độ mới chạy cỡ 0,13–0,9 MB/s mỗi luồng (telemetry lượng tử: 1,6–6 MB/s), và giải nén chậm gần như nén.

Trong lúc fuzz còn tìm ra **một lỗi mất dữ liệu có từ trước** trong codec `ts`, xem mục 1.

## 1. Lỗi mất dữ liệu đã có sẵn trong `ts`

Khi hai mẫu liền nhau trong một cột cách nhau quá xa, phần dư cần hơn 32 bit thô, nhưng range coder chỉ ghi được 32. Các bit cao bị bỏ **không báo gì**. Lệnh nén vẫn báo thành công, và chỉ tới lúc giải mới hiện `CRC mismatch, output discarded`.

Đo trên cột timestamp có vài quãng ngắt, bản cũ:

| Đơn vị | Ngắt vẫn giải được | Ngắt làm hỏng archive |
|---|---|---|
| micro giây | 5 giờ | từ 6 giờ |
| mili giây | 200 ngày | từ 250 ngày |

Đã sửa ở `src/codec_ts.c`, có test hồi quy và test đó thất bại đúng như mong đợi trên bản cũ. Dữ liệu không dính lỗi cho ra archive giống bản cũ từng byte.

**Archive `ts` tạo bằng bản cũ nên được kiểm bằng `pp t`** khi file gốc còn giữ. CRC không cho dữ liệu sai lọt ra ngoài, nhưng archive đã hỏng thì không cứu được từ chính nó.

## 2. MP3

Cỡ block mặc định 4 MB. Phần trăm là dung lượng giảm được; V2 và packMP3 đo trong báo cáo trước, trên cùng file.

| Nhóm | File | `pp -k mp3` | dx-audio V2 | packMP3 | pp so với V2 |
|---|---:|---:|---:|---:|---:|
| 10 file của tác giả dx-audio | 10 | **28,24%** | 26,78% | 23,36% | nhỏ hơn 2,0% |
| File độc lập (MPEG-1) | 15 | **18,05%** | 15,21% | 12,36% | nhỏ hơn 3,3% |
| Chỉ file không dùng để tinh chỉnh | 17 | **22,25%** | 20,17% | 17,12% | nhỏ hơn 2,6% |
| MPEG-2/2.5, V2 từ chối | 6 | **19,90%** | – | – | – |

`pp` nhỏ hơn V2 ở 24/25 file. **Còn thua ở *Go Lucky***: 34,87% so với 36,45%.

**Điều cần biết khi đọc dòng "không dùng để tinh chỉnh".** Các hằng số chỉ được chỉnh trên 8 file đánh dấu `tuned_on`. Nhưng ý tưởng tìm đoạn nhạc giống nhau (dưới đây) nảy ra sau khi tôi thấy bản đầu thua V2 ở *Go Lucky* và *Cave Explorer*, tức hai file ngoài tập tinh chỉnh. Vậy hai file này không còn là kiểm chứng mù hoàn toàn. Nếu bỏ phần đó, bản đầu vẫn nhỏ hơn V2 1,9% trên 17 file này và thắng 15/17.

### Cái gì tạo ra khác biệt

- **Ngoại suy tín hiệu.** Chạy ngược filterbank, kéo dài từng dải tần bằng dự đoán tuyến tính, rồi biến đổi xuôi. Cách này cho ước lượng có dấu, nên nén được cả bit dấu, thứ mà packMP3 và V2 gần như phải lưu nguyên.
- **Tìm đoạn nghe giống.** Nhạc lặp lại mà bit không lặp lại. Codec giữ phác thảo phổ của từng granule, tìm quãng cũ giống hiện tại nhất ở tầm ngắn và tầm dài, rồi dùng phần tiếp theo của nó làm tham chiếu. Trên *Cave Explorer* mức giảm đi từ 33,29% lên 44,39%, trên *Epic* từ 17,75% lên 23,89%. Phần lớn file khác gần như không đổi.

### Độ bền

27/27 file dị dạng khôi phục đúng từng byte: CRC, dual channel, ép M/S, cắt đầu, cắt đuôi, 50 byte hỏng, rác ở giữa, hai file khác tần số nối nhau. V2 từ chối vài loại trong số đó. MP3 free-format không được tháo ra mà đi qua `lz` (giảm 3,8%).

## 3. Dữ liệu tổng quát

Sáu file lấy từ gói công khai, chọn sau khi mô hình đã xong. Byte sau nén:

| File | Gốc | `pp -k lz` | `xz -9e` | `zpaq -m5` | `pp -x` |
|---|---:|---:|---:|---:|---:|
| tsc.js | 5.897.721 | 832.800 | 712.740 | **491.716** | 500.703 |
| countries-50m.json | 756.420 | 215.726 | 204.708 | 157.281 | **149.578** |
| sql-wasm.wasm | 655.300 | 280.687 | 272.428 | 231.947 | **227.408** |
| peppers3.tif | 786.568 | 611.230 | 586.596 | 411.536 | **354.445** |
| libharfbuzz.so | 2.015.265 | 755.156 | 674.136 | 594.070 | **572.867** |
| house_lo.wav | 78.464 | 53.080 | 55.056 | 51.308 | **49.672** |
| **Tổng** | 10.189.738 | 2.748.679 | 2.505.664 | 1.937.858 | **1.854.673** |

`tsc.js` thua `zpaq` vì block 4 MB cắt đôi file. Với `-b 16` còn 487.674 byte, nhỏ hơn `zpaq`. Bộ nén mạnh nhất hiện nay (paq8px, cmix) chưa được so; chúng chậm hơn nhiều và gần như chắc chắn nhỏ hơn.

## 4. Video

Khung hình giải ra từ hai clip H.264 công khai. Giải H.264 là tất định nên ai cũng có lại đúng các điểm ảnh này. Tỷ lệ nén:

| Clip | `pp -k vid` | FFV1 | x264 veryslow | `pp -x` |
|---|---:|---:|---:|---:|
| phòng ngủ 1280×720, máy quay gần như đứng yên | 6,49x | 7,24x | 8,71x | **10,34x** |
| mèo 480×360, cầm tay, rung và nhoè | 7,94x | 6,51x | **12,56x** | 12,51x |

Hai clip là quá ít để nói chung. Chúng đã qua nén mất mát một lần nên sạch nhiễu hơn cảm biến thật, điều này có lợi cho mọi bộ nén trong bảng. Trên sáu clip tôi dùng khi phát triển, x264 vẫn thắng ở hai clip ảnh trượt đều.

## 5. Telemetry

4 MB đầu của mỗi file trong corpus **tổng hợp**; hình dạng dữ liệu này đã được xem khi thiết kế nên không phải kiểm chứng mù.

| File | `xz -9e` | `pp -k ts` | `pp -x` |
|---|---:|---:|---:|
| battery-soc | 99,3x | 152,4x | **297,8x** |
| historian-timestamped | 7,39x | 20,27x | **31,87x** |
| scada-interleaved | 9,88x | 17,40x | **19,98x** |
| pv-power | 8,18x | 10,34x | **11,73x** |
| sensor-nan-gaps | 8,41x | 13,67x | **14,22x** |
| grid-freq | 15,76x | 20,36x | **20,73x** |
| sensor-resting | 1869x | 2005x | **7207x** |
| noise-worstcase | 1,09x | 1,14x | **1,19x** |

Chuỗi nào vốn chỉ là nhiễu quanh một mức (grid-freq) thì gần như không còn gì để lấy thêm.

## 6. Tốc độ và RAM

Một luồng, máy 4 lõi. Benchmark chạy 4 tiến trình cùng lúc nên thời gian chỉ đúng về bậc độ lớn.

| Phương pháp | Nén | Giải | RAM đỉnh |
|---|---|---|---:|
| `mp3` | 0,14 MB/s | 0,13 MB/s | 99 MB |
| `-x` byte tổng quát | 0,2 MB/s | 0,2 MB/s | 82 MB |
| `-x` video | 0,4–0,8 MB/s | 0,7–0,9 MB/s | 155 MB |
| `-x` telemetry lượng tử | 1,6–6 MB/s | 2,4–9 MB/s | 106 MB |

RAM tăng theo số luồng: `mp3` với 4 luồng dùng 282 MB. dx-audio V2 cũng ở mức chậm này (10,9 MB mất khoảng 70 giây, so với 56 giây của `pp`, đo ở hai lúc khác nhau).

## 7. Kiểm chứng

| Phép kiểm | Kết quả |
|---|---|
| `tests/test-roundtrip.sh` | 27/27 |
| `tests/test-max.sh` | 58/58, gồm 160 archive bị phá: không cái nào cho output sai |
| Fuzz bộ giải dưới ASan + UBSan | 168 block bị phá, 0 lỗi |
| Nén lại toàn bộ benchmark bằng **clang -O3**, so với bản **gcc -O2** | **94/94 archive trùng hash** |
| gcc -O2, clang -O2, gcc -O0, gcc -O3 -march=native trên 32 file nhỏ | trùng hash cả 32 |
| Chế độ thường so với bản trước, 18 file | giống từng byte |

Fuzz còn tìm ra 5 chỗ tràn số nguyên hoặc dịch bit không xác định. Test với file MP3 nối nhau tìm ra một lỗi ngữ cảnh lệch giữa bộ nén và bộ giải. Tất cả đã sửa trước khi đo.

Tự kiểm lại:

```bash
make bench-max-check
```

Lệnh này tải corpus, đối chiếu SHA-256, nén lại và so hash từng archive với [bảng kết quả](benchmark-261225-max-results.csv).

## 8. Thứ đã thử và bỏ

| Ý tưởng | Kết quả |
|---|---|
| MP3: trộn hai bộ dự đoán tín hiệu (dài và ngắn) bằng bình phương tối thiểu | lãi 0,04%, chậm gấp đôi |
| MP3: bậc LPC 48–64, lịch sử 30 granule | lãi 0,06% |
| MP3: bậc LPC thấp cho dải cao | tệ hơn |
| MP3: bảng 2^20 ô thay vì 2^19 | tốn gấp đôi RAM cho phần lãi rất nhỏ |
| MP3: một tham chiếu "đoạn giống" thay vì hai | kém 0,1%; nhạc lặp ngắn và lặp dài cần hai tầm nhìn khác nhau |

## Chưa làm

1. *Go Lucky*: V2 vẫn hơn 2,5%, chưa rõ nguyên nhân.
2. JPEG và deflate: báo cáo trước cho thấy còn lãi, nhưng mỗi thứ là một codec riêng.
3. Fuzz ở đây là phá ngẫu nhiên, chưa phải fuzz theo độ phủ (libFuzzer, afl).
4. Chưa thử trên máy big-endian hay ARM.
