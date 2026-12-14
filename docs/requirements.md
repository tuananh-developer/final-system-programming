# Requirements

## Functional Requirements

- FR-01: Copy a regular file to a new destination.
- FR-02: Copy binary and text file contents correctly.
- FR-03: Copy a directory recursively.
- FR-04: Preserve the directory hierarchy.
- FR-05: Automatically determine whether the source is a file or directory.
- FR-06: Report errors for missing sources and failed I/O operations.
- FR-07: When the destination is an existing directory, place the source inside it using the source basename; merge with an existing source-named directory and ask before replacing conflicting regular files or symbolic links.
- FR-08: Copy symbolic links as link objects without following their targets; reject unsupported special files.
- FR-09: On recursive copy failure, attempt to remove the destination tree created by that operation.
- FR-10: Preserve source access and modification timestamps for copied regular files, symbolic links, and directories where supported by the filesystem.

## Non-functional Requirements

- NFR-01: The program must be implemented in C.
- NFR-02: The program must run on Linux.
- NFR-03: Use POSIX file and directory APIs.
- NFR-04: Copy data in bounded-size blocks.
- NFR-05: Close file descriptors and directory streams after use.
- NFR-06: Compile with CMake and GCC.
