# Manual Testing Guide — File and Directory Copy Utility

Tài liệu này bao gồm **luồng demo nhanh** và các kịch bản kiểm thử thủ công bằng executable thật trên Linux. Mục đích là kiểm chứng kết quả trên filesystem, không thay thế bộ CTest tự động.

> Chạy lệnh từ thư mục gốc repository bằng Bash. Mọi fixture được tạo dưới `/tmp`, không dùng thư mục cá nhân hoặc dữ liệu thật. Tạo workspace một lần, giữ nguyên biến `WORK` trong terminal cho tới khi dọn dẹp. Không chạy `rm -rf /tmp`.

## A. Demo nhanh theo slide 11

### A1. Build và chạy CTest

Bản slide dùng thư mục build `build-gnu-cp`:

```bash
cmake -S . -B build-gnu-cp \
  -DCMAKE_C_FLAGS="-Wall -Wextra -Wpedantic -Werror"
cmake --build build-gnu-cp --parallel
ctest --test-dir build-gnu-cp --output-on-failure

BIN="$PWD/build-gnu-cp/final_system_programming"
WORK="$(mktemp -d /tmp/fsp-live-demo.XXXXXX)"
printf 'BIN=%s\nWORK=%s\n' "$BIN" "$WORK"
```

Mong đợi: build thành công và CTest báo **100% tests passed, 0 tests failed out of 4**. Nếu có target lỗi, dừng demo và đọc lỗi cụ thể; không nói rằng test đã pass.

### A2. Demo cây thư mục, FIFO và hard link

```bash
mkdir -p "$WORK/src/tree" "$WORK/destination"
printf 'shared inode payload\n' > "$WORK/src/tree/a"
ln "$WORK/src/tree/a" "$WORK/src/tree/b"
mkfifo "$WORK/src/tree/events"
ln -s a "$WORK/src/tree/current"

"$BIN" -av "$WORK/src/tree" "$WORK/destination/"

cmp "$WORK/src/tree/a" "$WORK/destination/tree/a"
test -p "$WORK/destination/tree/events"
test -L "$WORK/destination/tree/current"
test "$(readlink "$WORK/destination/tree/current")" = "a"
stat -c '%d:%i %n' \
  "$WORK/destination/tree/a" "$WORK/destination/tree/b"

test "$(stat -c '%d:%i' "$WORK/destination/tree/a")" = \
     "$(stat -c '%d:%i' "$WORK/destination/tree/b")" \
  && echo "HARD LINK: PASS"
echo "FILE CONTENT: PASS"
echo "FIFO TYPE: PASS"
echo "SYMLINK OBJECT: PASS"
```

Mong đợi: `cmp` không in khác biệt; `test -p` và `test -L` thành công; hai file `a` và `b` ở đích có cùng cặp device/inode. Đây là bằng chứng hard-link topology được giữ lại, không chỉ là nội dung giống nhau.

### A3. Tuỳ chọn demo thêm

- `-n`: chuẩn bị destination đã có, chạy copy và chứng minh nội dung cũ không đổi.
- `-i`: chạy trực tiếp trong terminal để hiện prompt; trả lời `s` hoặc `o`.
- `-u`: dùng `touch -t` tạo source cũ hơn destination để chứng minh source bị bỏ qua.
- Nhiều source: truyền hai file và một thư mục vào cùng một destination directory đã tồn tại.
- Device node: chỉ chạy trong VM/thư mục thử nghiệm riêng khi có quyền `CAP_MKNOD`; hướng dẫn ở mục 13.

## B. Chuẩn bị chung cho bộ kiểm thử thủ công

Nếu đã chạy phần A, có thể dùng lại `BIN` và `WORK`. Nếu chưa:

```bash
BIN="$PWD/build-gnu-cp/final_system_programming"
WORK="$(mktemp -d /tmp/final-system-programming-test.XXXXXX)"
printf 'Test workspace: %s\n' "$WORK"
```

Kiểm tra executable tồn tại:

```bash
test -x "$BIN" && echo "BINARY: OK"
"$BIN" --help
"$BIN" --version
```

Mỗi bài test dùng thư mục riêng bên dưới `$WORK`. Khi chạy lại một bài, chỉ xóa đúng thư mục bài đó, ví dụ `rm -rf -- "$WORK/03-recursive"`.

## 1. File rỗng, text, binary và file lớn

```bash
mkdir -p "$WORK/01-files/src" "$WORK/01-files/dest"
: > "$WORK/01-files/src/empty"
printf 'text payload\n' > "$WORK/01-files/src/text.txt"
python3 - "$WORK/01-files/src/binary.bin" "$WORK/01-files/src/large.bin" <<'PY'
import os, sys
with open(sys.argv[1], "wb") as f:
    f.write(bytes(range(256)) * 1024)
with open(sys.argv[2], "wb") as f:
    f.write(os.urandom(16 * 1024 * 1024))
PY

for name in empty text.txt binary.bin large.bin; do
  "$BIN" "$WORK/01-files/src/$name" "$WORK/01-files/dest/$name" || exit 1
  cmp "$WORK/01-files/src/$name" "$WORK/01-files/dest/$name" || exit 1
done
sha256sum "$WORK/01-files/src/large.bin" "$WORK/01-files/dest/large.bin"
```

Mong đợi: cả bốn lệnh copy và `cmp` đều thành công; hai SHA-256 của file lớn giống nhau.

## 2. Đường dẫn đích và đổi tên

```bash
mkdir -p "$WORK/02-target/directory"
printf 'rename payload\n' > "$WORK/02-target/source.txt"

"$BIN" "$WORK/02-target/source.txt" "$WORK/02-target/renamed.txt"
"$BIN" "$WORK/02-target/source.txt" "$WORK/02-target/directory/"
cmp "$WORK/02-target/source.txt" "$WORK/02-target/renamed.txt"
cmp "$WORK/02-target/source.txt" "$WORK/02-target/directory/source.txt"
```

Mong đợi: khi destination là file path chưa tồn tại, tên đích được dùng nguyên trạng; khi destination là directory, source được đặt vào đó theo basename.

## 3. Copy thư mục đệ quy mặc định

Không truyền `-R` ở lần đầu để chứng minh đệ quy là hành vi mặc định của dự án:

```bash
mkdir -p "$WORK/03-recursive/src/level1/level2" \
         "$WORK/03-recursive/src/empty-dir" \
         "$WORK/03-recursive/destination"
printf 'root\n' > "$WORK/03-recursive/src/root.txt"
printf 'deep\n' > "$WORK/03-recursive/src/level1/level2/deep.txt"
printf 'hidden\n' > "$WORK/03-recursive/src/.hidden"
ln -s root.txt "$WORK/03-recursive/src/current"

"$BIN" "$WORK/03-recursive/src" "$WORK/03-recursive/destination"
test -f "$WORK/03-recursive/destination/src/level1/level2/deep.txt"
test -f "$WORK/03-recursive/destination/src/.hidden"
test -d "$WORK/03-recursive/destination/src/empty-dir"
test -L "$WORK/03-recursive/destination/src/current"
test "$(readlink "$WORK/03-recursive/destination/src/current")" = "root.txt"
cmp "$WORK/03-recursive/src/level1/level2/deep.txt" \
    "$WORK/03-recursive/destination/src/level1/level2/deep.txt"
```

Mong đợi: thư mục nhiều tầng, thư mục rỗng, file ẩn và symlink đều xuất hiện ở đúng vị trí.

## 4. Cờ đệ quy tương thích `-R`, `-r`, `--recursive`

Các cờ này được chấp nhận nhưng không bật/tắt đệ quy; dự án đã copy thư mục đệ quy mặc định.

```bash
for flag in -R -r --recursive; do
  name="$(printf '%s' "$flag" | tr -cd '[:alnum:]')"
  mkdir -p "$WORK/04-recursive-flags/$name-dest"
  "$BIN" "$flag" "$WORK/03-recursive/src" "$WORK/04-recursive-flags/$name-dest" || exit 1
  test -f "$WORK/04-recursive-flags/$name-dest/src/level1/level2/deep.txt" || exit 1
done
```

Mong đợi: cả ba biến thể đều chạy được và cây thư mục con vẫn được copy.

## 5. Nhiều source trong cùng một lệnh

```bash
mkdir -p "$WORK/05-multiple/src/tree/sub" "$WORK/05-multiple/dest"
printf 'first\n' > "$WORK/05-multiple/src/first.txt"
printf 'second\n' > "$WORK/05-multiple/src/second.txt"
printf 'nested\n' > "$WORK/05-multiple/src/tree/sub/file.txt"

"$BIN" -v \
  "$WORK/05-multiple/src/first.txt" \
  "$WORK/05-multiple/src/second.txt" \
  "$WORK/05-multiple/src/tree" \
  "$WORK/05-multiple/dest"

cmp "$WORK/05-multiple/src/first.txt" "$WORK/05-multiple/dest/first.txt"
cmp "$WORK/05-multiple/src/second.txt" "$WORK/05-multiple/dest/second.txt"
cmp "$WORK/05-multiple/src/tree/sub/file.txt" \
    "$WORK/05-multiple/dest/tree/sub/file.txt"
```

Mong đợi: mỗi source được đặt theo basename trong destination directory; `-v` in mapping source → destination.

Điều kiện sai — nhiều source nhưng destination không phải directory tồn tại:

```bash
if "$BIN" "$WORK/05-multiple/src/first.txt" \
          "$WORK/05-multiple/src/second.txt" \
          "$WORK/05-multiple/not-a-directory"; then
  echo "UNEXPECTED SUCCESS"
else
  echo "EXPECTED FAILURE: multiple sources require a destination directory"
fi
```

## 6. Merge vào thư mục đích đã tồn tại

```bash
mkdir -p "$WORK/06-merge/src/sub" "$WORK/06-merge/dest/src/sub"
printf 'new root\n' > "$WORK/06-merge/src/root.txt"
printf 'new nested\n' > "$WORK/06-merge/src/sub/nested.txt"
printf 'source replaces this\n' > "$WORK/06-merge/src/sub/conflict.txt"
printf 'destination-only\n' > "$WORK/06-merge/dest/src/keep.txt"
printf 'old version\n' > "$WORK/06-merge/dest/src/sub/conflict.txt"

"$BIN" -f "$WORK/06-merge/src" "$WORK/06-merge/dest"

cmp "$WORK/06-merge/src/root.txt" "$WORK/06-merge/dest/src/root.txt"
cmp "$WORK/06-merge/src/sub/nested.txt" "$WORK/06-merge/dest/src/sub/nested.txt"
cmp "$WORK/06-merge/src/sub/conflict.txt" "$WORK/06-merge/dest/src/sub/conflict.txt"
test -f "$WORK/06-merge/dest/src/keep.txt"
```

Mong đợi: file mới được thêm, file xung đột được xử lý theo policy, file chỉ có ở destination vẫn còn. Đây là merge, không phải mirror; chương trình không xóa entry thừa ở destination.

## 7. Chính sách xung đột: mặc định, `-f`, `-n`, `-i`

### 7.1. Mặc định và `-f`: overwrite không hỏi

```bash
mkdir -p "$WORK/07-overwrite"
printf 'new source\n' > "$WORK/07-overwrite/src.txt"
printf 'old destination\n' > "$WORK/07-overwrite/dest.txt"
"$BIN" "$WORK/07-overwrite/src.txt" "$WORK/07-overwrite/dest.txt"
cmp "$WORK/07-overwrite/src.txt" "$WORK/07-overwrite/dest.txt"
```

Lặp lại với `-f` sau khi đổi nội dung source:

```bash
printf 'force overwrite\n' > "$WORK/07-overwrite/src.txt"
"$BIN" -f "$WORK/07-overwrite/src.txt" "$WORK/07-overwrite/dest.txt"
cmp "$WORK/07-overwrite/src.txt" "$WORK/07-overwrite/dest.txt"
```

### 7.2. `-n`: giữ nguyên destination

```bash
printf 'source should not replace\n' > "$WORK/07-overwrite/src.txt"
printf 'keep this destination\n' > "$WORK/07-overwrite/dest.txt"
"$BIN" -n "$WORK/07-overwrite/src.txt" "$WORK/07-overwrite/dest.txt"
grep -Fx 'keep this destination' "$WORK/07-overwrite/dest.txt"
```

Mong đợi: destination vẫn giữ nội dung cũ.

### 7.3. `-i`: prompt tương tác

Để người nghe thấy prompt thật, chạy lệnh trực tiếp và nhập câu trả lời trong terminal:

```bash
"$BIN" -i "$WORK/07-overwrite/src.txt" "$WORK/07-overwrite/dest.txt"
```

Các lựa chọn: `o` overwrite, `s` skip, `a` overwrite all, `n` skip all, `c` hoặc `q` cancel. Khi cần kiểm tra tự động không tương tác, có thể gửi câu trả lời qua pipe:

```bash
printf 's\n' | "$BIN" -i "$WORK/07-overwrite/src.txt" "$WORK/07-overwrite/dest.txt"
```

Lưu ý: dùng pipe chỉ để kiểm tra nhánh xử lý câu trả lời; nó không minh họa thao tác nhập trực tiếp của người dùng.

## 8. `-u`: chỉ cập nhật khi source mới hơn

```bash
mkdir -p "$WORK/08-update"
printf 'source old\n' > "$WORK/08-update/src.txt"
printf 'destination newer\n' > "$WORK/08-update/dest.txt"
touch -t 202001010000 "$WORK/08-update/src.txt"
touch -t 203001010000 "$WORK/08-update/dest.txt"
"$BIN" -u "$WORK/08-update/src.txt" "$WORK/08-update/dest.txt"
grep -Fx 'destination newer' "$WORK/08-update/dest.txt"

touch -t 204001010000 "$WORK/08-update/src.txt"
"$BIN" -u "$WORK/08-update/src.txt" "$WORK/08-update/dest.txt"
cmp "$WORK/08-update/src.txt" "$WORK/08-update/dest.txt"
```

Mong đợi: source cũ hơn bị bỏ qua; source mới hơn được copy. `-u` chỉ quyết định khi destination đã tồn tại.

## 9. \`-v\` và các long option

\`\`\`bash
mkdir -p "$WORK/09-options/dest"
printf 'verbose\n' > "$WORK/09-options/src.txt"
printf 'old destination\n' > "$WORK/09-options/dest/src.txt"

"$BIN" --verbose "$WORK/09-options/src.txt" "$WORK/09-options/dest/"
cmp "$WORK/09-options/src.txt" "$WORK/09-options/dest/src.txt"

printf 'keep destination\n' > "$WORK/09-options/dest/src.txt"
"$BIN" --no-clobber "$WORK/09-options/src.txt" "$WORK/09-options/dest/"
grep -Fx 'keep destination' "$WORK/09-options/dest/src.txt"

printf 'interactive source\n' > "$WORK/09-options/src.txt"
printf 'interactive destination\n' > "$WORK/09-options/dest/src.txt"
printf 's\n' | "$BIN" --interactive "$WORK/09-options/src.txt" "$WORK/09-options/dest/"
grep -Fx 'interactive destination' "$WORK/09-options/dest/src.txt"

touch -t 202001010000 "$WORK/09-options/src.txt"
touch -t 203001010000 "$WORK/09-options/dest/src.txt"
"$BIN" --update "$WORK/09-options/src.txt" "$WORK/09-options/dest/"
grep -Fx 'interactive destination' "$WORK/09-options/dest/src.txt"
\`\`\`

Các long option được parser hỗ trợ: \`--archive\`, \`--preserve=all\`, \`--no-clobber\`, \`--interactive\`, \`--verbose\`, \`--update\`, \`--recursive\`, \`--help\`, \`--version\`. Có thể kiểm tra alias archive tại mục 14.

Kiểm tra \`--\` kết thúc vùng parse option, cho phép dùng tên operand bắt đầu bằng dấu gạch ngang:

\`\`\`bash
mkdir -p "$WORK/09-options/dash-dest"
printf 'dash filename\n' > "$WORK/09-options/-source"
(
  cd "$WORK/09-options"
  "$BIN" -- -source dash-dest/
)
cmp "$WORK/09-options/-source" "$WORK/09-options/dash-dest/-source"
\`\`\`

## 10. Symbolic link và dangling symlink

```bash
mkdir -p "$WORK/10-symlink/src" "$WORK/10-symlink/dest"
printf 'real data\n' > "$WORK/10-symlink/src/real.txt"
ln -s real.txt "$WORK/10-symlink/src/current"
ln -s missing-target "$WORK/10-symlink/src/dangling"

"$BIN" -a "$WORK/10-symlink/src/current" "$WORK/10-symlink/dest/"
"$BIN" -a "$WORK/10-symlink/src/dangling" "$WORK/10-symlink/dest/"
test -L "$WORK/10-symlink/dest/current"
test -L "$WORK/10-symlink/dest/dangling"
test "$(readlink "$WORK/10-symlink/dest/current")" = "real.txt"
test "$(readlink "$WORK/10-symlink/dest/dangling")" = "missing-target"
```

Mong đợi: đích là chính symlink, không phải bản copy của file mà link trỏ tới. Dangling symlink cũng được giữ lại.

## 11. FIFO (named pipe)

```bash
mkdir -p "$WORK/11-fifo/src" "$WORK/11-fifo/dest"
mkfifo "$WORK/11-fifo/src/events"
"$BIN" -a "$WORK/11-fifo/src/events" "$WORK/11-fifo/dest/events"
test -p "$WORK/11-fifo/dest/events"
stat -c '%F %a %n' "$WORK/11-fifo/src/events" "$WORK/11-fifo/dest/events"
```

Mong đợi: `test -p` thành công; destination được nhận diện là FIFO.

## 12. Hard link và inode

```bash
mkdir -p "$WORK/12-hardlink/src" "$WORK/12-hardlink/dest"
printf 'same inode\n' > "$WORK/12-hardlink/src/a"
ln "$WORK/12-hardlink/src/a" "$WORK/12-hardlink/src/b"
stat -c '%d:%i %n' "$WORK/12-hardlink/src/a" "$WORK/12-hardlink/src/b"

"$BIN" -a "$WORK/12-hardlink/src" "$WORK/12-hardlink/dest"
stat -c '%d:%i %n' "$WORK/12-hardlink/dest/src/a" "$WORK/12-hardlink/dest/src/b"
test "$(stat -c '%d:%i' "$WORK/12-hardlink/dest/src/a")" = \
     "$(stat -c '%d:%i' "$WORK/12-hardlink/dest/src/b")"
```

Mong đợi: hai pathname đích cùng device/inode. Không dùng mỗi `cmp` để kết luận hard link được bảo toàn.

## 13. Character/block device node (tùy chọn, cần quyền)

Chỉ chạy trong VM hoặc môi trường test dùng riêng. Không tạo device node trong `/dev` hoặc thư mục hệ thống. Nếu `mknod` bị từ chối, ghi nhận SKIP do quyền/môi trường.

```bash
mkdir -p "$WORK/13-device/src" "$WORK/13-device/dest"
sudo mknod -m 0600 "$WORK/13-device/src/char-1-3" c 1 3
sudo mknod -m 0600 "$WORK/13-device/src/block-0-0" b 0 0
sudo "$BIN" -a "$WORK/13-device/src" "$WORK/13-device/dest"
test -c "$WORK/13-device/dest/src/char-1-3"
test -b "$WORK/13-device/dest/src/block-0-0"
stat -c '%F %t:%T %n' \
  "$WORK/13-device/src/char-1-3" "$WORK/13-device/dest/src/char-1-3" \
  "$WORK/13-device/src/block-0-0" "$WORK/13-device/dest/src/block-0-0"
```

Mong đợi: một character device và một block device được tạo với cùng major/minor. Đây là test phụ thuộc quyền; không xem `Operation not permitted` là lỗi logic nếu môi trường không cấp quyền.

## 14. Archive mode: mode, xattrs, ACL, ownership và alias

### 14.1. Permission bits

```bash
mkdir -p "$WORK/14-mode"
printf 'mode test\n' > "$WORK/14-mode/src"
chmod 0640 "$WORK/14-mode/src"
"$BIN" -a "$WORK/14-mode/src" "$WORK/14-mode/dest"
stat -c '%a %n' "$WORK/14-mode/src" "$WORK/14-mode/dest"
```

Mong đợi: mode source và destination giống nhau, ví dụ `640`.

### 14.2. Extended attributes

Cần Linux và filesystem hỗ trợ user xattr:

```bash
mkdir -p "$WORK/14-xattr"
printf 'xattr payload\n' > "$WORK/14-xattr/src"
python3 - "$WORK/14-xattr/src" <<'PY'
import os, sys
os.setxattr(sys.argv[1], "user.demo", b"hello-xattr")
PY
"$BIN" -a "$WORK/14-xattr/src" "$WORK/14-xattr/dest"
python3 - "$WORK/14-xattr/dest" <<'PY'
import os, sys
value = os.getxattr(sys.argv[1], "user.demo")
print(value)
assert value == b"hello-xattr"
PY
```

Mong đợi: giá trị xattr là `hello-xattr`. Nếu filesystem trả `Operation not supported`, ghi nhận SKIP theo môi trường.

### 14.3. POSIX ACL

Cần cài `acl` tools:

```bash
command -v setfacl
command -v getfacl
mkdir -p "$WORK/14-acl"
printf 'acl payload\n' > "$WORK/14-acl/src"
setfacl -m u:65534:r-- "$WORK/14-acl/src"
getfacl -cpn "$WORK/14-acl/src"
"$BIN" -a "$WORK/14-acl/src" "$WORK/14-acl/dest"
getfacl -cpn "$WORK/14-acl/dest"
getfacl -cpn "$WORK/14-acl/dest" | grep -Fx 'user:65534:r--'
```

Mong đợi: entry số `user:65534:r--` xuất hiện ở cả source và destination. Dùng `-n` của `getfacl` để tránh in tên tài khoản thay cho UID.

### 14.4. Ownership (cần quyền phù hợp)

```bash
mkdir -p "$WORK/14-owner"
printf 'owner payload\n' > "$WORK/14-owner/src"
sudo chown 65534:65534 "$WORK/14-owner/src"
stat -c '%u:%g %n' "$WORK/14-owner/src"
sudo "$BIN" -a "$WORK/14-owner/src" "$WORK/14-owner/dest"
stat -c '%u:%g %n' "$WORK/14-owner/dest"
```

Mong đợi: UID:GID ở đích trùng nguồn khi người chạy có đủ quyền. Nếu không được cấp quyền, đánh dấu SKIP/ghi nhận giới hạn môi trường.

### 14.5. Kiểm tra alias archive

`-a`, `-p`, `--archive` và `--preserve=all` đều bật archive mode trong dự án này:

```bash
for option in -a -p --archive --preserve=all; do
  target="$WORK/14-alias/$(printf '%s' "$option" | tr -cd '[:alnum:]')"
  mkdir -p "$(dirname "$target")"
  "$BIN" "$option" "$WORK/14-mode/src" "$target" || exit 1
  test "$(stat -c %a "$target")" = "$(stat -c %a "$WORK/14-mode/src")" || exit 1
done
```

Lưu ý: `-p` là alias riêng của dự án cho archive mode rộng hơn; không tuyên bố giống semantics GNU cp `-p`.

## 15. UNIX-domain socket bị từ chối

Một socket đang hoạt động không phải file dữ liệu có thể copy nguyên trạng. Tạo socket trong terminal 1:

```bash
mkdir -p "$WORK/15-socket"
python3 - "$WORK/15-socket/live.sock" <<'PY'
import socket, sys, time
s = socket.socket(socket.AF_UNIX)
s.bind(sys.argv[1])
print("Socket ready; keep this terminal running.")
try:
    time.sleep(120)
finally:
    s.close()
PY
```

Trong terminal 2, dùng cùng biến `BIN` và `WORK` (hoặc copy đúng giá trị đường dẫn đã in):

```bash
"$BIN" -a "$WORK/15-socket/live.sock" "$WORK/15-socket/copied.sock"
test -S "$WORK/15-socket/live.sock"
test ! -e "$WORK/15-socket/copied.sock"
```

Mong đợi: copy thất bại với lỗi không hỗ trợ (thường `Operation not supported`); source socket vẫn còn và destination không được tạo. Dừng terminal 1 bằng Ctrl+C.

## 16. Safety: cùng file, cùng inode và thư mục con của chính nó

### 16.1. Copy file lên chính nó

```bash
mkdir -p "$WORK/16-safety"
printf 'preserve original\n' > "$WORK/16-safety/file"
if "$BIN" -f "$WORK/16-safety/file" "$WORK/16-safety/file"; then
  echo "UNEXPECTED SUCCESS"
else
  echo "EXPECTED FAILURE"
fi
grep -Fx 'preserve original' "$WORK/16-safety/file"
```

### 16.2. Hai hard link cùng inode

```bash
printf 'same inode content\n' > "$WORK/16-safety/a"
ln "$WORK/16-safety/a" "$WORK/16-safety/b"
stat -c '%d:%i %n' "$WORK/16-safety/a" "$WORK/16-safety/b"
if "$BIN" -f "$WORK/16-safety/a" "$WORK/16-safety/b"; then
  echo "UNEXPECTED SUCCESS"
else
  echo "EXPECTED FAILURE"
fi
stat -c '%d:%i %n' "$WORK/16-safety/a" "$WORK/16-safety/b"
```

Mong đợi: hai trường hợp bị từ chối, dữ liệu gốc và quan hệ hard link không bị phá.

### 16.3. Không copy thư mục vào chính nó hoặc vào cây con

```bash
mkdir -p "$WORK/16-safety/tree/sub"
printf 'inside\n' > "$WORK/16-safety/tree/file.txt"

if "$BIN" "$WORK/16-safety/tree" "$WORK/16-safety/tree"; then
  echo "UNEXPECTED SUCCESS: same directory"
else
  echo "EXPECTED FAILURE: same directory"
fi

if "$BIN" "$WORK/16-safety/tree" "$WORK/16-safety/tree/sub/nested-copy"; then
  echo "UNEXPECTED SUCCESS: destination inside source"
else
  echo "EXPECTED FAILURE: destination inside source"
fi

test -f "$WORK/16-safety/tree/file.txt"
test ! -e "$WORK/16-safety/tree/sub/nested-copy"
```

Mong đợi: cả hai thao tác bị từ chối; source vẫn giữ nguyên và không xuất hiện cây copy lồng vô hạn.

## 17. Rollback khi cây đích mới gặp lỗi giữa chừng

Bài test này cần chứng minh **đã tạo ít nhất một entry ở đích trước khi gặp socket**, sau đó toàn bộ cây đích mới được dọn. Vì thứ tự `readdir()` phụ thuộc filesystem, script dưới đây tạo file cho đến khi quan sát thấy một file thường đứng trước socket trong thứ tự liệt kê thực tế.

```bash
mkdir -p "$WORK/17-rollback/src/payload" "$WORK/17-rollback/dest"
python3 - "$WORK/17-rollback/src/payload" <<'PY'
import os, socket, sys
root = sys.argv[1]
sock_path = os.path.join(root, "02-bad.sock")
sock = socket.socket(socket.AF_UNIX)
sock.bind(sock_path)
sock.close()

for i in range(10000):
    name = f"good-{i:04d}.txt"
    with open(os.path.join(root, name), "w", encoding="utf-8") as f:
        f.write("this entry must be visited before the socket\n")
    order = os.listdir(root)
    if order.index(name) < order.index("02-bad.sock"):
        print("Directory iteration order:", order)
        print("Verified: a regular file is before the socket.")
        break
else:
    raise SystemExit("Could not arrange a regular entry before the socket; retry in a new workspace.")
PY

if "$BIN" "$WORK/17-rollback/src" "$WORK/17-rollback/dest"; then
  echo "UNEXPECTED SUCCESS"
else
  echo "COPY FAILED AS EXPECTED"
fi

test ! -e "$WORK/17-rollback/dest/src" && echo "NEW TREE ROLLBACK: PASS"
test -S "$WORK/17-rollback/src/payload/02-bad.sock" && echo "SOURCE SOCKET PRESERVED: PASS"
find "$WORK/17-rollback/src" -maxdepth 2 -printf '%y %P\n' | sort
```

Mong đợi: lệnh copy thất bại tại socket; destination `dest/src` không còn; socket và các file nguồn vẫn còn. Nếu không sắp được thứ tự entry trước socket, chạy lại trong workspace mới thay vì kết luận rollback fail.

## 18. Dọn dữ liệu kiểm thử

Xem lại workspace trước khi xóa:

```bash
printf 'Workspace to remove: %s\n' "$WORK"
```

Sau khi chắc chắn đây đúng là thư mục test được tạo ở bước B:

```bash
rm -rf -- "$WORK"
```

Không thay lệnh này bằng `rm -rf /tmp` hoặc xóa thư mục ngoài workspace. Chính sách dọn `/tmp` khi reboot phụ thuộc cấu hình distro; không coi việc tắt máy là bảo đảm mọi file tạm đã bị xóa.

## 19. Bảng ghi nhận kết quả

| STT | Nhóm kiểm thử | PASS / FAIL / SKIP | Ghi chú / output |
|---:|---|---|---|
| 1 | File rỗng, text, binary, file lớn | | |
| 2 | Đường dẫn đích và đổi tên | | |
| 3 | Đệ quy mặc định, file ẩn, thư mục rỗng | | |
| 4 | `-R`, `-r`, `--recursive` | | |
| 5 | Nhiều source và destination không hợp lệ | | |
| 6 | Merge và conflict trong thư mục con | | |
| 7 | Default, `-f`, `-n`, `-i` | | |
| 8 | `-u` source cũ/mới | | |
| 9 | `-v`, long options, `--` | | |
| 10 | Symlink và dangling symlink | | |
| 11 | FIFO | | |
| 12 | Hard-link topology | | |
| 13 | Character/block device | | |
| 14 | Mode, xattr, ACL, ownership, archive aliases | | |
| 15 | UNIX socket bị từ chối | | |
| 16 | Cùng file, cùng inode, copy vào cây con | | |
| 17 | Rollback cây mới sau lỗi giữa chừng | | |
| 18 | CTest 4/4 targets | | |

Khi có lỗi, lưu command và output cụ thể. Ghi `SKIP` khi điều kiện môi trường không đáp ứng (ví dụ thiếu `setfacl`, filesystem không hỗ trợ xattr hoặc không có quyền `CAP_MKNOD`); không biến giới hạn môi trường thành kết luận lỗi của chức năng.

## 20. Giới hạn cần nêu khi demo

- Đây là implementation theo hướng POSIX/Linux, hỗ trợ một tập con GNU cp, không phải bản thay thế đầy đủ GNU coreutils cp.
- Thư mục được copy đệ quy mặc định; `-R/-r/--recursive` được chấp nhận để tương thích cú pháp.
- Trong dự án, `-p` là alias cho archive mode `-a`, không đồng nghĩa hoàn toàn với GNU cp `-p`.
- Archive mode giữ ownership khi được phép, mode bits, Linux xattrs/ACL và hard-link topology.
- FIFO và character/block device được tạo lại; device node phụ thuộc quyền và môi trường. UNIX-domain socket bị từ chối.
- Sparse-file optimization, reflink, SELinux context policy và toàn bộ bộ tùy chọn GNU cp chưa được triển khai.
- Merge vào thư mục đã tồn tại không transactional: nếu lỗi xảy ra giữa chừng, entry đã copy trước đó có thể vẫn còn.
- Rollback best-effort chỉ áp dụng cho cây đích mới được tạo.
- Backup/restore khi ghi đè chỉ best-effort cho lỗi I/O được phát hiện; không crash-safe hoặc atomic khi mất điện.
