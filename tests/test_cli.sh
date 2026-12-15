#!/bin/sh
set -eu

program=$1
root=$(mktemp -d "/tmp/fsp-cli.XXXXXX")
trap 'rm -rf "$root"' EXIT HUP INT TERM

mkdir "$root/src" "$root/dest"
printf 'one\n' > "$root/src/one.txt"
printf 'two\n' > "$root/src/two.txt"

"$program" -v "$root/src/one.txt" "$root/src/two.txt" "$root/dest" >"$root/verbose.out"
cmp "$root/src/one.txt" "$root/dest/one.txt"
cmp "$root/src/two.txt" "$root/dest/two.txt"
grep -F "'$root/src/one.txt' -> '$root/dest/one.txt'" "$root/verbose.out" >/dev/null

printf 'keep\n' > "$root/dest/one.txt"
"$program" -n "$root/src/one.txt" "$root/dest"
grep -Fx 'keep' "$root/dest/one.txt" >/dev/null
"$program" -f "$root/src/one.txt" "$root/dest/one.txt"
cmp "$root/src/one.txt" "$root/dest/one.txt"

# Default mode overwrites without prompting, as GNU cp does.
printf 'old default\n' > "$root/dest/default.txt"
printf 'new default\n' > "$root/src/default.txt"
"$program" "$root/src/default.txt" "$root/dest/default.txt"
cmp "$root/src/default.txt" "$root/dest/default.txt"

# Interactive mode honors both skip and overwrite answers.
printf 'interactive source\n' > "$root/src/interactive.txt"
printf 'keep this\n' > "$root/dest/interactive.txt"
printf 's\n' | "$program" -i "$root/src/interactive.txt" "$root/dest/interactive.txt"
grep -Fx 'keep this' "$root/dest/interactive.txt" >/dev/null
printf 'o\n' | "$program" -i "$root/src/interactive.txt" "$root/dest/interactive.txt"
cmp "$root/src/interactive.txt" "$root/dest/interactive.txt"

printf 'newer\n' > "$root/dest/two.txt"
touch -t 203001010000 "$root/dest/two.txt"
"$program" -u "$root/src/two.txt" "$root/dest/two.txt"
grep -Fx 'newer' "$root/dest/two.txt" >/dev/null

mkdir "$root/src/tree"
printf 'linked data\n' > "$root/src/tree/a"
ln "$root/src/tree/a" "$root/src/tree/b"
mkfifo "$root/src/tree/events"
chmod 0640 "$root/src/tree/a"
"$program" -a "$root/src/tree" "$root/dest"
test -p "$root/dest/tree/events"
test "$(stat -c %i "$root/dest/tree/a")" = "$(stat -c %i "$root/dest/tree/b")"
test "$(stat -c %a "$root/src/tree/a")" = "$(stat -c %a "$root/dest/tree/a")"

# Repeating one source operand must not remove its shared destination.
mkdir "$root/dest/repeated"
"$program" -a "$root/src/tree/a" "$root/src/tree/a" "$root/dest/repeated"
cmp "$root/src/tree/a" "$root/dest/repeated/a"

# A second recursive copy merges into the existing tree and replaces its FIFO.
"$program" -a "$root/src/tree" "$root/dest"
test -p "$root/dest/tree/events"
test "$(stat -c %i "$root/dest/tree/a")" = "$(stat -c %i "$root/dest/tree/b")"

# Refuse to copy a FIFO onto the same inode instead of unlinking the source.
mkfifo "$root/src/self-fifo"
if "$program" -f "$root/src/self-fifo" "$root/src/self-fifo"; then
    echo "copying a special file onto itself unexpectedly succeeded" >&2
    exit 1
fi
test -p "$root/src/self-fifo"

ln -s missing-target "$root/src/dangling"
"$program" -a "$root/src/dangling" "$root/dest"
test -L "$root/dest/dangling"
test "$(readlink "$root/dest/dangling")" = "missing-target"

# Archive mode copies Linux user xattrs.
printf 'metadata payload\n' > "$root/src/metadata.txt"
python3 -c 'import os,sys; os.setxattr(sys.argv[1], "user.fsp-test", b"archive-xattr")' "$root/src/metadata.txt"
"$program" -a "$root/src/metadata.txt" "$root/dest/metadata.txt"
python3 -c 'import os,sys; assert os.getxattr(sys.argv[1], "user.fsp-test") == b"archive-xattr"' "$root/dest/metadata.txt"

# Archive mode removes destination-only attributes rather than retaining stale metadata.
printf 'clean source metadata\n' > "$root/src/clean-metadata.txt"
printf 'old destination metadata\n' > "$root/dest/clean-metadata.txt"
python3 -c 'import os,sys; os.setxattr(sys.argv[1], "user.source-only", b"source")' "$root/src/clean-metadata.txt"
python3 -c 'import os,sys; os.setxattr(sys.argv[1], "user.destination-only", b"stale")' "$root/dest/clean-metadata.txt"
"$program" -a "$root/src/clean-metadata.txt" "$root/dest/clean-metadata.txt"
python3 -c 'import os,sys; p=sys.argv[1]; assert os.getxattr(p, "user.source-only") == b"source"; assert not os.listxattr(p) or "user.destination-only" not in os.listxattr(p)' "$root/dest/clean-metadata.txt"

# When POSIX ACL tools are installed, archive mode must retain the ACL xattr.
if command -v setfacl >/dev/null 2>&1; then
    printf 'acl payload\n' > "$root/src/acl.txt"
    setfacl -m u:65534:r-- "$root/src/acl.txt"
    "$program" -a "$root/src/acl.txt" "$root/dest/acl.txt"
    getfacl -cnp "$root/dest/acl.txt" | grep -F 'user:65534:r--' >/dev/null
fi

echo "CLI integration scenarios passed."
