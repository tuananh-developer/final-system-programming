# Automated tests

## Build and run

    cmake -S . -B build -DCMAKE_C_FLAGS="-Wall -Wextra -Wpedantic -Werror"
    cmake --build build --clean-first
    ctest --test-dir build --output-on-failure

The file_copy CTest target builds src/file_copy.c into a separate test executable.
On Linux with GCC or Clang, GNU-compatible linker --wrap support is used to inject
deterministic read(), write(), close(), and lstat() behavior. This exercises failure
paths without filling a disk, changing machine-wide permissions, or relying on
actual hardware I/O failures.

## Coverage

| Area | Scenarios |
| --- | --- |
| Basic file I/O | Text, binary (including NUL bytes), empty file, and a file larger than the 64 KiB copy buffer |
| Destination semantics | Existing destination is rejected with EEXIST and its contents remain unchanged |
| File types | Symlink, FIFO, and directory sources are rejected |
| Filesystem identity | Destination is a new inode, not another hard-link name for the source |
| Permissions | Destination creation mode is filtered by the process umask |
| Failure cleanup | Injected read error, short write followed by EIO, and destination close error all remove the incomplete destination |
| Source close | A source-close error is reported after all bytes have been copied; the completed destination remains intact |
| Signal interruptions | EINTR is injected once into read() and write() to verify retry behavior |
| TOCTOU hardening | A controlled pathname-change race checks O_NOFOLLOW against a raced symlink and O_NONBLOCK against a raced FIFO |

## Relationship to the supplied course material

- Chapter 02 – File descriptors and basic I/O: open(), read(), write(), close(),
  O_CREAT, O_EXCL, O_NONBLOCK, O_NOFOLLOW, and actual byte counts returned by
  read()/write(). The short-write test verifies that write_full() handles partial
  transfers before the injected error. EINTR tests cover interrupted system calls.
- Chapter 03 – stat() and permissions: lstat(), fstat(), struct stat, st_mode,
  and umask(). Tests verify file-type rejection and the resulting destination mode
  when the source mode is passed to open() under a restrictive mask.
- Chapter 04 – Unix filesystem and links: symbolic links are distinct filesystem
  objects; the copy routine must reject the link itself rather than copy its target.
  A copied file has a distinct inode, unlike a hard link.
- Lecture 12 – Advanced I/O: O_NONBLOCK and fcntl() are part of the nonblocking-I/O
  discussion. The FIFO race test proves that a path changed to a FIFO after lstat()
  does not leave open() blocked indefinitely.

## Scope and limitations

- This suite tests copy_file() directly. Directory traversal and recursive rollback
  are covered by the separate directory-copy work.
- The permission test documents current behavior: destination mode is subject to
  process umask; exact mode preservation is not promised.
- The source-close test documents current API behavior. A source close error is
  returned after EOF and after the destination has been closed successfully. It
  does not mean the completed destination bytes should be deleted.
- Syscall fault-injection tests are enabled on Linux with GCC/Clang and a
  GNU-compatible linker. Other toolchains run the functional tests but skip the
  injected-failure cases.
