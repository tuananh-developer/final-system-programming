# File and Directory Copy Utility

A POSIX-oriented C implementation of a recursive file-copy utility.

## Build and test

```sh
cmake -S . -B build
cmake --build build --parallel
ctest --test-dir build --output-on-failure
```

## CLI

```sh
./build/final_system_programming [OPTION]... SOURCE... DESTINATION
```

Supported options: `-i` (prompt), `-n` (no-clobber), `-f` (overwrite),
`-u` (update only), `-v` (verbose), `-R/-r` (recursive compatibility),
and `-a/-p/--archive` (preserve metadata). Multiple sources require an
existing destination directory. Recursive directory copy remains the default
for compatibility with the original project.

Archive mode preserves ownership when permitted, mode bits, Linux extended
attributes (including POSIX ACL xattrs), and hard-link relationships across
the source operands processed by one program invocation. Permission or
filesystem limitations are reported; archive mode is not silently best-effort.

FIFO and character/block device nodes are recreated. Creating device nodes
usually requires elevated privileges. UNIX-domain sockets are not copyable
filesystem objects and are rejected.

## Deliberate limitations

This is not a complete GNU coreutils `cp` replacement. It does not implement
the full GNU option set, sparse-file optimization, reflinks, SELinux context
policy, or crash-safe transactional overwrite. Existing-directory merges can
leave already copied entries in place if a later operation fails. Device-node
creation depends on OS permissions and filesystem support. Linux xattrs/ACL
preservation is Linux-specific; other platforms report it as unsupported.
