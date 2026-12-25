# Đóng góp cho pied-piper

Ba thứ có ích nhất, theo thứ tự: **một file làm pp hỏng**, **một phép đo cho thấy số ở đây sai**, và **một cải tiến kèm số đo**.

## Trước khi gửi mã

Dự án theo [PolyForm Noncommercial](LICENSE) và có bán giấy phép thương mại, nên mọi đóng góp mã cần đồng ý với [CLA](CLA.md). Bạn giữ bản quyền, nhưng cho phép chủ dự án cấp phép lại phần đó, kể cả có thu tiền. Trong pull request đầu tiên, hãy đăng đúng câu này:

> I have read the pied-piper CLA (CLA.md) and I agree to it for this and all my future contributions.

Báo lỗi, gửi số đo và góp ý không cần CLA.

Với thay đổi lớn, xin mở issue trước để khỏi mất công. [ROADMAP.md](ROADMAP.md) ghi các bài toán đang mở và mốc cần vượt.

## Báo lỗi

Ghi lệnh đã chạy, thông báo lỗi, hệ điều hành và compiler. Nếu được, kèm file nhỏ nhất còn gây lỗi, miễn là bạn có quyền chia sẻ nó.

Lỗi khôi phục sai dữ liệu được ưu tiên trước mọi việc khác. Nếu lỗi có thể bị lợi dụng để tấn công (chẳng hạn ghi ra ngoài bộ nhớ khi giải một file `.pp`), xin gửi riêng tới minhdatplus@gmail.com thay vì mở issue công khai.

## Yêu cầu với mã

- **C99, không thêm thư viện ngoài**, không cảnh báo với `-Wall -Wextra`.
- **Lossless tuyệt đối.** Đầu vào nào cũng phải khôi phục đúng từng byte. File hỏng phải bị từ chối, không bao giờ thoát mã 0 với output sai.
- **Tất định.** Archive chỉ phụ thuộc đầu vào và tuỳ chọn nén, không phụ thuộc compiler, cờ build hay số luồng. Mô hình thích nghi chỉ dùng số nguyên.
- **Không phá định dạng cũ.** Archive v2 và v3 đã tạo phải tiếp tục giải được. Đổi định dạng thì tăng số phiên bản.
- **Không chép mã có giấy phép không tương thích**, gồm cả GPL và LGPL. Dùng mã của người khác thì ghi nguồn vào [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).

## Kiểm trước khi gửi

```bash
make test
```

```bash
make test-fuzz
```

Nếu đụng tới mã C, chạy cả bộ test trên bản có sanitizer:

```bash
make test-san
```

Nếu đụng tới bộ giải, chạy thêm fuzz (cần clang có libFuzzer):

```bash
make fuzz
```

Nếu đổi output của `-x`, `mp3`, `jpg` hoặc `zip`, đo lại và gửi kèm CSV mới:

```bash
make bench-max
```

Nếu không định đổi output, lệnh này phải báo `0 differ`:

```bash
make bench-max-check
```

## Quy tắc về số đo

- Nêu file nào, cỡ block nào, đối thủ phiên bản nào. Dữ liệu tổng hợp phải ghi là tổng hợp.
- File đã dùng để tinh chỉnh thì đánh dấu `tuned_on` trong `bench/max-corpus.json` và báo số riêng cho các file còn lại.
- Báo cả file bị tệ đi, không chỉ tổng.
- **Kết quả âm cũng đáng gửi.** Ý tưởng không thành, kèm số đo, giúp người sau khỏi đi lại đường đó. Thêm báo cáo vào `plans/reports/`.
