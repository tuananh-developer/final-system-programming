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
 * Copy one regular file.
 * The destination must not already exist.
 * Return 0 on success, -1 on failure (errno is set).
 */
int copy_file(const char *src, const char *dst);

/*
 * Replace an existing regular destination file with a copied source file.
 * The old destination is kept as a temporary backup until the copy succeeds.
 */
int copy_file_overwrite(const char *src, const char *dst);

/*
 * Copy a directory recursively.
 * The destination must not already exist.
 * Return 0 on success, -1 on failure (errno is set).
 */
int copy_directory(const char *src, const char *dst);

/*
 * Dispatch a source path to file or directory copy.
 * Symbolic links and special files are not supported.
 */
int copy_path(const char *src, const char *dst);

/*
 * Interactive application-level copy:
 * - a file copied to an existing directory is placed inside it by basename;
 * - a directory copied to an existing directory is merged into it;
 * - regular-file name conflicts are delegated to the supplied handler.
 *
 * A missing handler treats conflicts as cancellation. Existing destination
 * directories are never removed. A merge may leave already-copied entries
 * in place if a later entry fails or the user cancels.
 */
int copy_path_interactive(
    const char *src,
    const char *dst,
    copy_conflict_handler on_conflict,
    void *context
);

#endif
