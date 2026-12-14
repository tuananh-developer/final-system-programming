#ifndef COPY_H
#define COPY_H

typedef enum {
    COPY_CONFLICT_OVERWRITE,
    COPY_CONFLICT_SKIP,
    COPY_CONFLICT_CANCEL
} copy_conflict_action;

typedef copy_conflict_action (*copy_conflict_handler)(
    const char *src,
    const char *dst,
    void *context
);

/*
 * Copy one regular file to a new destination.
 * Return 0 on success, -1 on failure (errno is set).
 */
int copy_file(const char *src, const char *dst);

/*
 * Overwrite an existing regular destination in place.
 * The destination inode, ownership, ACLs, and ordinary extended attributes
 * are retained in typical cases; source access/modification timestamps are
 * applied. A private temporary backup restores old bytes and timestamps if
 * an I/O error is detected during the copy.
 */
int copy_file_overwrite(const char *src, const char *dst);

/*
 * Copy a directory recursively to a destination that must not exist.
 * Return 0 on success, -1 on failure (errno is set).
 */
int copy_directory(const char *src, const char *dst);

/*
 * Copy a symbolic link itself, without following its target.
 * Access and modification timestamps are preserved where supported.
 */
int copy_symlink(const char *src, const char *dst);

/*
 * Atomically replace a non-directory destination with a copied symbolic link.
 */
int copy_symlink_overwrite(const char *src, const char *dst);

/*
 * Non-interactive low-level dispatcher. The destination must not exist.
 * Regular files, directories and symbolic links are supported; other special
 * files are rejected. File and directory access/modification timestamps are
 * preserved.
 */
int copy_path(const char *src, const char *dst);

/*
 * Interactive application-level copy with cp-style directory destination
 * semantics:
 * - a file copied to an existing directory is placed inside by basename;
 * - a directory copied to an existing directory is placed inside it by
 *   source basename;
 * - if that source-named directory already exists, its contents are merged;
 * - regular-file conflicts are delegated to the supplied handler.
 *
 * A missing handler treats conflicts as cancellation. Existing destination
 * directories and skipped files are never removed. A merge may leave
 * successfully copied entries in place if a later entry fails or is cancelled.
 */
int copy_path_interactive(
    const char *src,
    const char *dst,
    copy_conflict_handler on_conflict,
    void *context
);

#endif
