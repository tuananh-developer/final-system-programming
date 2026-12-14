# Automated tests

## Build and run

    cmake -S . -B build -DCMAKE_C_FLAGS="-Wall -Wextra -Wpedantic -Werror"
    cmake --build build --clean-first
    ctest --test-dir build --output-on-failure

The `file_copy` and `directory_merge` CTest targets build the implementation modules into separate test executables. On Linux with GCC or Clang, GNU-compatible linker `--wrap` support is used to inject deterministic syscall failures (`read()`, `write()`, `close()`, `lstat()`, `fsync()`, and `ftruncate()`). This exercises failure paths without filling a disk, changing machine-wide permissions, or relying on actual hardware I/O failures.

## Coverage

| Area | Scenarios |
| --- | --- |
| Basic file I/O | Text, binary (including NUL bytes), empty file, and a file larger than the 64 KiB copy buffer |
| Destination semantics | Low-level `copy_file()` rejects existing destinations; the interactive CLI follows `cp`-style source-basename placement for directory copies into existing directories |
| File conflicts | Overwrite, skip, overwrite all, skip all, and cancel |
| Overwrite safety | Existing destination inode, hard links, ownership, ACLs, and ordinary metadata are retained (subject to Linux kernel security rules); old bytes are backed up before modifying the file |
| Overwrite rollback | Injected post-truncation `read()`, `write()`, and `fsync()` failures restore the original destination bytes; a failed restore retains the `/tmp` backup file |
| File types | Symlink, FIFO, and directory sources are rejected |
| Filesystem identity | A newly created destination file has a distinct inode from the source |
| Permissions | New destination creation mode is filtered by the process `umask` |
| Failure cleanup | Injected read error, short write followed by `EIO`, and destination close error in the low-level file-copy suite remove incomplete new destinations |
| Signal interruptions | `EINTR` is injected once into `read()` and `write()` in the low-level file-copy suite |
| TOCTOU hardening | Controlled pathname-change tests verify `O_NOFOLLOW` and `O_NONBLOCK` in the low-level file-copy suite |
| Directory merging | Existing source-named target directories are merged, including nested directories; trailing-slash source paths and file/directory type conflicts are checked |

## Relationship to the supplied course material

- Chapter 02 – File descriptors and basic I/O: `open()`, `read()`, `write()`, `close()`, `O_CREAT`, `O_EXCL`, `O_NONBLOCK`, `O_NOFOLLOW`, `lseek()`, `ftruncate()`, `fsync()`, and actual byte counts returned by `read()`/`write()`. Short writes and `EINTR` are covered by the low-level file-copy tests.
- Chapter 03 – `stat()` and permissions: `lstat()`, `fstat()`, `struct stat`, `st_mode`, and `umask()`. Tests verify file-type rejection, inode identity, and ordinary permission retention when overwriting an existing destination in place.
- Chapter 04 – Unix filesystem and links: symbolic links are distinct filesystem objects; the source link itself is rejected. In-place overwrite preserves the destination inode, so other hard links continue to refer to the same file.
- Lecture 12 – Advanced I/O: `O_NONBLOCK` prevents opening a raced FIFO from blocking before `fstat()` validates the opened object.

## Scope and limitations

- The low-level `copy_file()` and `copy_directory()` APIs still require a new destination. The command-line application implements interactive conflict handling and `cp`-style destination-directory semantics above these primitives.
- Existing-file overwrite reads the old destination into a mode-`0600` temporary backup under `/tmp` before changing it. The existing destination must therefore be readable as well as writable, and `/tmp` must have enough free space for the old file. If backup creation fails, the destination is not modified.
- Existing-file overwrite retains the destination inode, ownership, ACLs, ordinary extended attributes, and hard-link relationships in typical cases. On Linux, modifying file contents can clear `S_ISUID`/`S_ISGID` mode bits (unless the caller holds `CAP_FSETID`) and removes the `security.capability` extended attribute; the implementation does not reapply privilege metadata. File contents and normal write timestamps change, and source timestamps or sparse-file layout are not copied.
- Directory merging is not transactional: files copied before a later error or cancellation remain in the destination. Existing destination directories and skipped files are not removed.
- Symbolic links and special files remain unsupported by this project.
