# Manual Testing Guide — File and Directory Copy Utility

Tài liệu này hướng dẫn kiểm thử **thủ công bằng executable thật** trên Linux. Mỗi chức năng là một kịch bản độc lập: chuẩn bị dữ liệu, chạy chương trình, xác minh kết quả. Không phải script tự động; không cần chạy toàn bộ cùng lúc.

> Thực hiện tại thư mục gốc repository bằng Bash. Toàn bộ dữ liệu test được tạo trong một thư mục riêng dưới `/tmp`, không nằm trong repository hoặc `$HOME`. Không chọn dữ liệu hệ thống hay thư mục đang chứa dữ liệu quan trọng. `/tmp` thường được hệ thống dọn theo chính sách tmpfiles khi khởi động hoặc theo tuổi dữ liệu; thời điểm dọn cụ thể tùy cấu hình distro, không nên xem việc tắt máy là bảo đảm tuyệt đối rằng mọi file trong `/tmp` đã bị xóa.

## 1. Build và chuẩn bị

```bash
cmake -S . -B build
cmake --build build --parallel

BIN="$PWD/build/final_system_programming"
WORK="$(mktemp -d /tmp/final-system-programming-test.XXXXXX)"
echo "Test workspace: $WORK"
"$BIN" --help
"$BIN" --version
```

Nếu build đã tồn tại và muốn build sạch:

```bash
cmake --build build --clean-first --parallel
```

Mỗi mục dưới đây có thư mục riêng. Nếu chạy lại một mục, xóa đúng thư mục test của mục đó trước khi tạo lại, ví dụ: `rm -rf "$WORK/01-file"`.

## 2. Copy file thường

Chuẩn bị:

```bash
mkdir -p "$WORK/01-file/src" "$WORK/01-file/dest"
printf 'Hello from source\n' > "$WORK/01-file/src/hello.txt"
```

Chạy và kiểm tra:

```bash
"$BIN" "$WORK/01-file/src/hello.txt" "$WORK/01-file/dest/"
cat "$WORK/01-file/dest/hello.txt"
cmp "$WORK/01-file/src/hello.txt" "$WORK/01-file/dest/hello.txt"
echo $?
```

Mong đợi: file đích có nội dung giống source; `cmp` trả về `0`.

## 3. Copy file với tên đích khác

```bash
mkdir -p "$WORK/02-rename"
printf 'rename test\n' > "$WORK/02-rename/source.txt"
"$BIN" "$WORK/02-rename/source.txt" "$WORK/02-rename/result.txt"
cmp "$WORK/02-rename/source.txt" "$WORK/02-rename/result.txt"
```

Mong đợi: chương trình tạo `result.txt` với nội dung giống source.

## 4. Copy thư mục đệ quy

```bash
mkdir -p "$WORK/03-directory/src/sub1/sub2" "$WORK/03-directory/dest"
printf 'root\n' > "$WORK/03-directory/src/root.txt"
printf 'level 1\n' > "$WORK/03-directory/src/sub1/one.txt"
printf 'level 2\n' > "$WORK/03-directory/src/sub1/sub2/two.txt"

"$BIN" -R "$WORK/03-directory/src" "$WORK/03-directory/dest"
diff -r "$WORK/03-directory/src" "$WORK/03-directory/dest/src"
find "$WORK/03-directory/dest/src" -printf '%y %P\n' | sort
```

Mong đợi: cây thư mục con được giữ nguyên, `diff -r` không báo khác biệt. Dự án tự copy thư mục đệ quy; `-R/-r` được chấp nhận để quen cú pháp GNU cp.

## 5. Nhiều source trong một lệnh

```bash
mkdir -p "$WORK/04-multiple/src" "$WORK/04-multiple/dest"
printf 'first\n' > "$WORK/04-multiple/src/first.txt"
printf 'second\n' > "$WORK/04-multiple/src/second.txt"

"$BIN" -v "$WORK/04-multiple/src/first.txt" \
  "$WORK/04-multiple/src/second.txt" "$WORK/04-multiple/dest"

cmp "$WORK/04-multiple/src/first.txt" "$WORK/04-multiple/dest/first.txt"
cmp "$WORK/04-multiple/src/second.txt" "$WORK/04-multiple/dest/second.txt"
```

Mong đợi: hai file được đặt vào destination theo basename và `-v` in mapping source → destination.

Kiểm tra điều kiện sai (nhiều source nhưng đích không phải thư mục tồn tại):

```bash
"$BIN" "$WORK/04-multiple/src/first.txt" \
  "$WORK/04-multiple/src/second.txt" "$WORK/04-multiple/not-a-directory"
```

Mong đợi: lệnh thất bại và báo destination phải là thư mục.

## 6. Chính sách ghi đè mặc định và `-f`

Mặc định chương trình ghi đè mà không hỏi:

```bash
mkdir -p "$WORK/06-overwrite"
printf 'old\n' > "$WORK/06-overwrite/dest.txt"
printf 'new\n' > "$WORK/06-overwrite/src.txt"
"$BIN" "$WORK/06-overwrite/src.txt" "$WORK/06-overwrite/dest.txt"
cat "$WORK/06-overwrite/dest.txt"
cmp "$WORK/06-overwrite/src.txt" "$WORK/06-overwrite/dest.txt"
```

Mong đợi: destination có nội dung `new`.

`-f` cũng chọn ghi đè không hỏi:

```bash
printf 'again\n' > "$WORK/06-overwrite/src.txt"
"$BIN" -f "$WORK/06-overwrite/src.txt" "$WORK/06-overwrite/dest.txt"
cmp "$WORK/06-overwrite/src.txt" "$WORK/06-overwrite/dest.txt"
```

Lưu ý: `-f` trong dự án này chọn chế độ overwrite; chưa mô phỏng đầy đủ mọi trường hợp retry của GNU cp.

## 7. `-i`: hỏi trước khi ghi đè

Chuẩn bị hai file cùng tên:

```bash
mkdir -p "$WORK/07-interactive"
printf 'source version\n' > "$WORK/07-interactive/src.txt"
printf 'destination version\n' > "$WORK/07-interactive/dest.txt"
```

Trả lời `s` để bỏ qua:

```bash
printf 's\n' | "$BIN" -i "$WORK/07-interactive/src.txt" "$WORK/07-interactive/dest.txt"
cat "$WORK/07-interactive/dest.txt"
```

Mong đợi: nội dung vẫn là `destination version`.

Trả lời `o` để ghi đè:

```bash
printf 'o\n' | "$BIN" -i "$WORK/07-interactive/src.txt" "$WORK/07-interactive/dest.txt"
cmp "$WORK/07-interactive/src.txt" "$WORK/07-interactive/dest.txt"
```

Các lựa chọn khác: `a` = overwrite all, `n` = skip all, `c/q` = cancel.

## 8. `-n`: không ghi đè

```bash
mkdir -p "$WORK/08-no-clobber"
printf 'source\n' > "$WORK/08-no-clobber/src.txt"
printf 'keep destination\n' > "$WORK/08-no-clobber/dest.txt"

"$BIN" -n "$WORK/08-no-clobber/src.txt" "$WORK/08-no-clobber/dest.txt"
cat "$WORK/08-no-clobber/dest.txt"
```

Mong đợi: destination vẫn là `keep destination`.

## 9. `-u`: chỉ cập nhật khi source mới hơn

```bash
mkdir -p "$WORK/09-update"
printf 'source old\n' > "$WORK/09-update/src.txt"
printf 'destination newer\n' > "$WORK/09-update/dest.txt"
touch -t 202001010000 "$WORK/09-update/src.txt"
touch -t 203001010000 "$WORK/09-update/dest.txt"
stat -c '%y %n' "$WORK/09-update/src.txt" "$WORK/09-update/dest.txt"

"$BIN" -u "$WORK/09-update/src.txt" "$WORK/09-update/dest.txt"
cat "$WORK/09-update/dest.txt"
```

Mong đợi: destination vẫn là `destination newer`, vì source cũ hơn.

Thử chiều ngược lại:

```bash
touch -t 203501010000 "$WORK/09-update/src.txt"
"$BIN" -u "$WORK/09-update/src.txt" "$WORK/09-update/dest.txt"
cat "$WORK/09-update/dest.txt"
```

Mong đợi: destination được cập nhật. `-u` được đánh giá khi có xung đột đích; ví dụ này dùng file thường.

## 10. `-v`: hiển thị thao tác

```bash
mkdir -p "$WORK/10-verbose"
printf 'verbose demo\n' > "$WORK/10-verbose/src.txt"
"$BIN" -v "$WORK/10-verbose/src.txt" "$WORK/10-verbose/dest.txt"
```

Mong đợi: terminal in đường dẫn source → destination; file vẫn được copy chính xác.

## 11. Symbolic link

```bash
mkdir -p "$WORK/11-symlink/src" "$WORK/11-symlink/dest"
printf 'real data\n' > "$WORK/11-symlink/src/real.txt"
ln -s real.txt "$WORK/11-symlink/src/link.txt"
ln -s missing-target "$WORK/11-symlink/src/dangling"

"$BIN" -a "$WORK/11-symlink/src/link.txt" "$WORK/11-symlink/dest/"
"$BIN" -a "$WORK/11-symlink/src/dangling" "$WORK/11-symlink/dest/"

test -L "$WORK/11-symlink/dest/link.txt"
test -L "$WORK/11-symlink/dest/dangling"
readlink "$WORK/11-symlink/dest/link.txt"
readlink "$WORK/11-symlink/dest/dangling"
```

Mong đợi: cả hai destination đều là symlink; `readlink` in ra `real.txt` và `missing-target`. Dangling link cũng phải được copy mà không đi theo target.

## 12. FIFO (named pipe)

```bash
mkdir -p "$WORK/12-fifo/src" "$WORK/12-fifo/dest"
mkfifo "$WORK/12-fifo/src/events"
"$BIN" -a "$WORK/12-fifo/src/events" "$WORK/12-fifo/dest/events"
stat -c '%F %a %n' "$WORK/12-fifo/src/events" "$WORK/12-fifo/dest/events"
test -p "$WORK/12-fifo/dest/events"
```

Mong đợi: `test -p` thành công; destination được nhận diện là FIFO.

## 13. Hard link: kiểm tra inode

```bash
mkdir -p "$WORK/13-hardlink/src" "$WORK/13-hardlink/dest"
printf 'shared inode content\n' > "$WORK/13-hardlink/src/a.txt"
ln "$WORK/13-hardlink/src/a.txt" "$WORK/13-hardlink/src/b.txt"
stat -c '%i %n' "$WORK/13-hardlink/src/a.txt" "$WORK/13-hardlink/src/b.txt"

"$BIN" -a "$WORK/13-hardlink/src" "$WORK/13-hardlink/dest"
stat -c '%i %n' "$WORK/13-hardlink/dest/src/a.txt" "$WORK/13-hardlink/dest/src/b.txt"

test "$(stat -c %i "$WORK/13-hardlink/dest/src/a.txt")" = \
     "$(stat -c %i "$WORK/13-hardlink/dest/src/b.txt")"
```

Mong đợi: hai file đích có cùng inode number. Chỉ so sánh nội dung bằng `cmp` không đủ chứng minh hard-link topology được giữ.

## 14. Archive mode `-a`: mode, xattrs, ACL và ownership

### 14.1. Permission bits

```bash
mkdir -p "$WORK/14-mode/src" "$WORK/14-mode/dest"
printf 'permission test\n' > "$WORK/14-mode/src/data.txt"
chmod 0640 "$WORK/14-mode/src/data.txt"
"$BIN" -a "$WORK/14-mode/src/data.txt" "$WORK/14-mode/dest/data.txt"
stat -c '%a %n' "$WORK/14-mode/src/data.txt" "$WORK/14-mode/dest/data.txt"
```

Mong đợi: mode bits source và destination bằng nhau (ví dụ `640`).

### 14.2. Extended attributes (Linux)

Cần Python 3 và filesystem hỗ trợ user xattrs:

```bash
mkdir -p "$WORK/14-xattr"
printf 'xattr payload\n' > "$WORK/14-xattr/src.txt"
python3 - "$WORK/14-xattr/src.txt" <<'PY'
import os, sys
os.setxattr(sys.argv[1], "user.demo", b"hello-xattr")
PY

"$BIN" -a "$WORK/14-xattr/src.txt" "$WORK/14-xattr/dest.txt"
python3 - "$WORK/14-xattr/dest.txt" <<'PY'
import os, sys
value = os.getxattr(sys.argv[1], "user.demo")
print(value)
assert value == b"hello-xattr"
PY
```

Mong đợi: in `b'hello-xattr'`. Nếu filesystem báo `Operation not supported`, ghi nhận môi trường không hỗ trợ và thử trên filesystem Linux có xattrs.

### 14.3. POSIX ACL (nếu cài acl tools)

```bash
command -v setfacl
command -v getfacl
```

Nếu có cả hai lệnh:

```bash
mkdir -p "$WORK/14-acl"
printf 'acl payload\n' > "$WORK/14-acl/src.txt"
setfacl -m u:65534:r-- "$WORK/14-acl/src.txt"
getfacl -cp "$WORK/14-acl/src.txt"

"$BIN" -a "$WORK/14-acl/src.txt" "$WORK/14-acl/dest.txt"
getfacl -cp "$WORK/14-acl/dest.txt"
```

Mong đợi: ACL entry `user:65534:r--` có mặt trên destination. Nếu chưa cài `setfacl/getfacl`, đánh dấu SKIP.

### 14.4. Ownership (phụ thuộc quyền)

```bash
mkdir -p "$WORK/14-owner"
printf 'owner test\n' > "$WORK/14-owner/src.txt"
stat -c '%u:%g %n' "$WORK/14-owner/src.txt"
"$BIN" -a "$WORK/14-owner/src.txt" "$WORK/14-owner/dest.txt"
stat -c '%u:%g %n' "$WORK/14-owner/dest.txt"
```

Mong đợi: owner/group được giữ khi user chạy có đủ quyền. Nếu không đủ quyền, archive mode có thể báo lỗi. Không cần chạy toàn bộ chương trình bằng root chỉ để demo các mục khác.

## 15. Character/block device node (tùy chọn, cần quyền)

Chỉ thử trong VM hoặc môi trường test dùng riêng. Tạo device node cần quyền `CAP_MKNOD`, có thể bị container hoặc filesystem chặn. Không tạo node tùy tiện trong `/dev` hay thư mục hệ thống.

Nếu môi trường đã có sẵn một device node thử nghiệm an toàn, copy với `-a`, rồi xác minh bằng:

```bash
stat -c '%F %t:%T %n' /path/to/source-device /path/to/copied-device
```

Nếu nhận `Operation not permitted`, ghi nhận giới hạn quyền và đánh dấu SKIP; không xem đó là bằng chứng chức năng không tồn tại.

## 16. UNIX-domain socket: xác nhận bị từ chối

Socket là endpoint đang hoạt động, không phải file dữ liệu có thể copy nguyên trạng. Dự án chủ động từ chối loại này.

Terminal 1 — tạo socket tạm:

```bash
mkdir -p "$WORK/16-socket"
python3 - "$WORK/16-socket/live.sock" <<'PY'
import socket, sys, time
s = socket.socket(socket.AF_UNIX)
s.bind(sys.argv[1])
print("Socket ready; press Ctrl+C to stop.")
try:
    time.sleep(120)
finally:
    s.close()
PY
```

Trong lúc tiến trình trên đang chạy, mở terminal 2:

```bash
"$BIN" -a "$WORK/16-socket/live.sock" "$WORK/16-socket/copied.sock"
```

Mong đợi: lệnh thất bại với lỗi không hỗ trợ (thường là `Operation not supported`). Đây là giới hạn có chủ đích.

## 17. Merge vào thư mục đích đã tồn tại

```bash
mkdir -p "$WORK/17-merge/src/sub" "$WORK/17-merge/dest/src"
printf 'new root\n' > "$WORK/17-merge/src/root.txt"
printf 'new nested\n' > "$WORK/17-merge/src/sub/nested.txt"
printf 'old file\n' > "$WORK/17-merge/dest/src/old.txt"

"$BIN" -a "$WORK/17-merge/src" "$WORK/17-merge/dest"
find "$WORK/17-merge/dest/src" -type f -printf '%P\n' | sort
```

Mong đợi:
- File mới xuất hiện tại destination.
- File chỉ có ở destination như `old.txt` vẫn còn.
- Đây là merge, không phải mirror; chương trình không tự xóa file thừa của destination.

## 18. Timestamps

```bash
mkdir -p "$WORK/18-time/src" "$WORK/18-time/dest"
printf 'timestamp test\n' > "$WORK/18-time/src/file.txt"
touch -t 202402031234 "$WORK/18-time/src/file.txt"
"$BIN" -a "$WORK/18-time/src/file.txt" "$WORK/18-time/dest/file.txt"
stat -c '%y %n' "$WORK/18-time/src/file.txt" "$WORK/18-time/dest/file.txt"
```

Mong đợi: atime/mtime được bảo toàn trong giới hạn filesystem và quyền hiện tại. `stat` ở đây hiển thị mtime; để xem cả atime dùng `stat -c '%x %y %n' <file>`.

## 19. Copy vào chính file / cùng inode

File thường:

```bash
mkdir -p "$WORK/19-same-file"
printf 'keep me\n' > "$WORK/19-same-file/file.txt"
"$BIN" -f "$WORK/19-same-file/file.txt" "$WORK/19-same-file/file.txt"
cat "$WORK/19-same-file/file.txt"
```

Mong đợi: thao tác bị từ chối và source vẫn còn nguyên.

FIFO:

```bash
mkdir -p "$WORK/19-same-fifo"
mkfifo "$WORK/19-same-fifo/pipe"
"$BIN" -f "$WORK/19-same-fifo/pipe" "$WORK/19-same-fifo/pipe"
test -p "$WORK/19-same-fifo/pipe"
```

Mong đợi: không unlink source; FIFO vẫn tồn tại.

## 20. Dọn dữ liệu test

Sau khi hoàn tất, xóa đúng thư mục workspace đã tạo ở bước 1:

```bash
rm -rf -- "$WORK"
```

Lệnh này chỉ xóa thư mục tạm được gán trong biến `WORK`. Có thể kiểm tra đường dẫn trước khi xóa bằng:

```bash
printf '%s\n' "$WORK"
```

Không thay bằng `rm -rf /tmp` hoặc xóa toàn bộ `/tmp`. Nếu tắt máy mà chưa dọn thủ công, hệ thống thường sẽ xử lý dữ liệu `/tmp` theo chính sách riêng, nhưng không có bảo đảm chung cho mọi bản phân phối Linux.

## 21. Tổng hợp kết quả kiểm thử

Ghi lại từng mục theo bảng:

| STT | Chức năng | PASS / FAIL / SKIP | Output / ghi chú |
|---:|---|---|---|
| 1 | Copy file và đổi tên đích | | |
| 2 | Copy thư mục đệ quy | | |
| 3 | Multi-source | | |
| 4 | Overwrite mặc định, `-f` | | |
| 5 | `-i` | | |
| 6 | `-n` | | |
| 7 | `-u` | | |
| 8 | `-v` | | |
| 9 | Symbolic link | | |
| 10 | FIFO | | |
| 11 | Hard link | | |
| 12 | Mode bits | | |
| 13 | Xattrs | | |
| 14 | ACL | | |
| 15 | Ownership | | |
| 16 | Device node | | |
| 17 | UNIX socket bị từ chối | | |
| 18 | Merge thư mục | | |
| 19 | Timestamp | | |
| 20 | Cùng inode | | |

Khi có lỗi, lưu đầy đủ command và output; không chỉ ghi “fail”. Có thể xem thông tin hệ thống bằng:

```bash
uname -a
cat /etc/os-release
gcc --version
cmake --version
findmnt -T "$WORK"
```

## 22. Giới hạn cần nêu khi demo

- Đây là implementation theo hướng POSIX/Linux, hỗ trợ một tập con GNU cp, không phải bản thay thế đầy đủ GNU coreutils cp.
- Thư mục được copy đệ quy mặc định; `-R/-r` chỉ được chấp nhận như flag tương thích.
- `-p` là alias cho archive mode `-a` trong dự án, rộng hơn ý nghĩa GNU cp thông thường.
- Archive mode giữ ownership khi đủ quyền, mode, Linux xattrs/ACL và hard-link topology.
- Device node phụ thuộc quyền và filesystem; UNIX socket bị từ chối.
- Sparse-file optimization, reflink, SELinux context policy và toàn bộ bộ tùy chọn GNU cp chưa được triển khai.
- Merge vào thư mục đã tồn tại không transactional: nếu lỗi xảy ra giữa chừng, các entry đã copy trước đó có thể vẫn còn.
- Backup/restore khi ghi đè chỉ best-effort cho lỗi I/O được phát hiện; không crash-safe hay power-failure atomic.

## 23. Lưu ý khi trình diễn

Nên demo từng tính năng bằng thư mục test riêng. Dùng:
- `cmp`, `diff -r`: so nội dung.
- `stat`: xem inode, mode, owner và timestamps.
- `readlink` và `test -L`: xác nhận symbolic link.
- `test -p`: xác nhận FIFO.
- `getfacl` / Python `os.getxattr`: kiểm tra metadata Linux.

Không kết luận tính năng bị lỗi chỉ vì máy không có công cụ ACL, filesystem không hỗ trợ xattrs, hoặc user không có quyền tạo device node. Ghi rõ PASS/FAIL/SKIP theo điều kiện thực tế của môi trường.
