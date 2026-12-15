#define _POSIX_C_SOURCE 200809L
#define _XOPEN_SOURCE 700

#include "copy.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#define COPY_BUFFER_SIZE 65536

static char *join_path(const char *parent, const char *name)
{
    size_t parent_len = strlen(parent);
    size_t name_len = strlen(name);
    size_t separator =
        parent_len > 0 && parent[parent_len - 1] != '/' ? 1U : 0U;

    if (parent_len > SIZE_MAX - separator - 1 ||
        name_len > SIZE_MAX - parent_len - separator - 1) {
        errno = ENAMETOOLONG;
        return NULL;
    }

    size_t total_len = parent_len + separator + name_len + 1;
    char *result = malloc(total_len);
    if (result == NULL) {
        return NULL;
    }

    memcpy(result, parent, parent_len);
    size_t position = parent_len;

    if (separator != 0) {
        result[position++] = '/';
    }

    memcpy(result + position, name, name_len);
    result[position + name_len] = '\0';
    return result;
}

static int is_same_or_inside(const char *parent, const char *candidate)
{
    size_t parent_len = strlen(parent);

    if (strcmp(parent, candidate) == 0) {
        return 1;
    }

    return strncmp(parent, candidate, parent_len) == 0 &&
           candidate[parent_len] == '/';
}

static int validate_merge_paths(const char *src, const char *dst)
{
    char *source_real = realpath(src, NULL);
    if (source_real == NULL) {
        return -1;
    }

    char *destination_real = realpath(dst, NULL);
    if (destination_real == NULL) {
        int saved_errno = errno;
        free(source_real);
        errno = saved_errno;
        return -1;
    }

    int invalid =
        strcmp(source_real, "/") == 0 ||
        is_same_or_inside(source_real, destination_real);

    free(source_real);
    free(destination_real);

    if (invalid) {
        errno = EINVAL;
        return -1;
    }

    return 0;
}

static copy_conflict_action ask_conflict(
    const char *src,
    const char *dst,
    copy_conflict_handler on_conflict,
    void *context
)
{
    if (on_conflict == NULL) {
        return COPY_CONFLICT_CANCEL;
    }

    return on_conflict(src, dst, context);
}

static int set_blocking_mode(int fd)
{
    int flags = fcntl(fd, F_GETFL);
    if (flags < 0) {
        return -1;
    }

    if ((flags & O_NONBLOCK) != 0 &&
        fcntl(fd, F_SETFL, flags & ~O_NONBLOCK) < 0) {
        return -1;
    }

    return 0;
}

static int write_all(int fd, const unsigned char *buffer, size_t length)
{
    size_t written = 0;

    while (written < length) {
        ssize_t count = write(fd, buffer + written, length - written);
        if (count < 0) {
            if (errno == EINTR) {
                continue;
            }
            return -1;
        }
        if (count == 0) {
            errno = EIO;
            return -1;
        }
        written += (size_t)count;
    }

    return 0;
}

static int copy_stream(int source_fd, int destination_fd)
{
    unsigned char buffer[COPY_BUFFER_SIZE];

    for (;;) {
        ssize_t count = read(source_fd, buffer, sizeof(buffer));
        if (count < 0) {
            if (errno == EINTR) {
                continue;
            }
            return -1;
        }
        if (count == 0) {
            return 0;
        }

        if (write_all(destination_fd, buffer, (size_t)count) < 0) {
            return -1;
        }
    }
}

static int restore_file_contents(
    int backup_fd,
    int destination_fd,
    const struct stat *original_info
)
{
    if (ftruncate(destination_fd, 0) < 0 ||
        lseek(backup_fd, 0, SEEK_SET) < 0 ||
        lseek(destination_fd, 0, SEEK_SET) < 0) {
        return -1;
    }

    if (copy_stream(backup_fd, destination_fd) < 0) {
        return -1;
    }

    struct timespec original_times[2] = {
        original_info->st_atim,
        original_info->st_mtim
    };
    if (futimens(destination_fd, original_times) < 0) {
        return -1;
    }

    return fsync(destination_fd);
}

/*
 * Overwrite an existing regular file in place.
 *
 * A private backup in /tmp allows the old bytes to be restored if reading the
 * source, writing the destination, or syncing the destination fails. Because
 * the destination inode is not replaced, its inode identity, hard links,
 * ownership, ACLs, and ordinary extended attributes are retained. On Linux,
 * modifying file contents can clear S_ISUID/S_ISGID mode bits (unless the
 * caller holds CAP_FSETID) and removes the security.capability extended
 * attribute; this function does not attempt to reapply privilege metadata.
 */
int copy_file_overwrite(const char *src, const char *dst)
{
    if (src == NULL || dst == NULL) {
        errno = EINVAL;
        return -1;
    }

    int source_fd = -1;
    int destination_fd = -1;
    int backup_fd = -1;
    char backup_path[] = "/tmp/fsp-overwrite-XXXXXX";
    int backup_created = 0;
    int keep_backup = 0;
    int result = -1;
    int saved_errno = 0;
    int destination_modified = 0;

    source_fd = open(src, O_RDONLY | O_NOFOLLOW | O_NONBLOCK);
    if (source_fd < 0) {
        return -1;
    }

    struct stat source_info;
    if (fstat(source_fd, &source_info) < 0) {
        saved_errno = errno;
        goto cleanup;
    }
    if (!S_ISREG(source_info.st_mode)) {
        saved_errno = ENOTSUP;
        goto cleanup;
    }
    if (set_blocking_mode(source_fd) < 0) {
        saved_errno = errno;
        goto cleanup;
    }

    destination_fd = open(
        dst,
        O_RDWR | O_NOFOLLOW | O_NONBLOCK
    );
    if (destination_fd < 0) {
        saved_errno = errno;
        goto cleanup;
    }

    struct stat destination_info;
    if (fstat(destination_fd, &destination_info) < 0) {
        saved_errno = errno;
        goto cleanup;
    }
    if (!S_ISREG(destination_info.st_mode)) {
        saved_errno = ENOTSUP;
        goto cleanup;
    }
    if (source_info.st_dev == destination_info.st_dev &&
        source_info.st_ino == destination_info.st_ino) {
        saved_errno = EINVAL;
        goto cleanup;
    }
    if (set_blocking_mode(destination_fd) < 0) {
        saved_errno = errno;
        goto cleanup;
    }

    backup_fd = mkstemp(backup_path);
    if (backup_fd < 0) {
        saved_errno = errno;
        goto cleanup;
    }
    backup_created = 1;

    if (lseek(destination_fd, 0, SEEK_SET) < 0 ||
        copy_stream(destination_fd, backup_fd) < 0 ||
        fsync(backup_fd) < 0) {
        saved_errno = errno;
        goto cleanup;
    }

    if (lseek(source_fd, 0, SEEK_SET) < 0) {
        saved_errno = errno;
        goto cleanup;
    }

    if (ftruncate(destination_fd, 0) < 0) {
        saved_errno = errno;
        goto cleanup;
    }
    destination_modified = 1;

    if (lseek(destination_fd, 0, SEEK_SET) < 0 ||
        copy_stream(source_fd, destination_fd) < 0) {
        saved_errno = errno;

        if (restore_file_contents(
                backup_fd, destination_fd, &destination_info) < 0) {
            int restore_errno = errno;
            keep_backup = 1;
            fprintf(
                stderr,
                "Warning: could not restore the original destination. "
                "Its backup remains at %s\n",
                backup_path
            );
            saved_errno = restore_errno;
        }
        goto cleanup;
    }

    struct timespec source_times[2] = {
        source_info.st_atim,
        source_info.st_mtim
    };
    if (futimens(destination_fd, source_times) < 0 ||
        fsync(destination_fd) < 0) {
        saved_errno = errno;

        if (restore_file_contents(
                backup_fd, destination_fd, &destination_info) < 0) {
            int restore_errno = errno;
            keep_backup = 1;
            fprintf(
                stderr,
                "Warning: could not restore the original destination. "
                "Its backup remains at %s\n",
                backup_path
            );
            saved_errno = restore_errno;
        }
        goto cleanup;
    }

    result = 0;

cleanup:
    if (source_fd >= 0 && close(source_fd) < 0 && result == 0) {
        result = -1;
        saved_errno = errno;
    }

    if (destination_fd >= 0 && close(destination_fd) < 0) {
        if (result == 0) {
            result = -1;
            saved_errno = errno;
            if (backup_created) {
                keep_backup = 1;
                fprintf(
                    stderr,
                    "Warning: destination close failed; original bytes "
                    "are retained in %s\n",
                    backup_path
                );
            }
        }
    }

    if (backup_fd >= 0 && close(backup_fd) < 0) {
        if (result == 0) {
            result = -1;
            saved_errno = errno;
        }
        keep_backup = 1;
    }

    if (backup_created && !keep_backup) {
        if (unlink(backup_path) < 0 && errno != ENOENT && result == 0) {
            result = -1;
            saved_errno = errno;
        }
    }

    (void)destination_modified;

    if (result < 0) {
        errno = saved_errno != 0 ? saved_errno : EIO;
    }

    return result;
}

static int copy_symlink_interactive(
    const char *src,
    const char *dst,
    copy_conflict_handler on_conflict,
    void *context
)
{
    struct stat destination_info;

    if (lstat(dst, &destination_info) < 0) {
        if (errno == ENOENT) {
            return copy_symlink(src, dst);
        }
        return -1;
    }

    if (S_ISDIR(destination_info.st_mode)) {
        errno = EISDIR;
        return -1;
    }
    if (!S_ISREG(destination_info.st_mode) &&
        !S_ISLNK(destination_info.st_mode)) {
        errno = ENOTSUP;
        return -1;
    }

    copy_conflict_action action =
        ask_conflict(src, dst, on_conflict, context);

    if (action == COPY_CONFLICT_SKIP) {
        return 0;
    }
    if (action == COPY_CONFLICT_OVERWRITE) {
        return copy_symlink_overwrite(src, dst);
    }

    errno = ECANCELED;
    return -1;
}

static int copy_regular_file_interactive(
    const char *src,
    const char *dst,
    copy_conflict_handler on_conflict,
    void *context
)
{
    struct stat destination_info;

    if (lstat(dst, &destination_info) < 0) {
        if (errno == ENOENT) {
            return copy_file(src, dst);
        }
        return -1;
    }

    if (!S_ISREG(destination_info.st_mode)) {
        errno = ENOTSUP;
        return -1;
    }

    struct stat source_info;
    if (lstat(src, &source_info) < 0) {
        return -1;
    }

    if (source_info.st_dev == destination_info.st_dev &&
        source_info.st_ino == destination_info.st_ino) {
        errno = EINVAL;
        return -1;
    }

    copy_conflict_action action =
        ask_conflict(src, dst, on_conflict, context);

    if (action == COPY_CONFLICT_SKIP) {
        return 0;
    }
    if (action == COPY_CONFLICT_OVERWRITE) {
        return copy_file_overwrite(src, dst);
    }

    errno = ECANCELED;
    return -1;
}

static int copy_special_interactive(
    const char *src,
    const char *dst,
    copy_conflict_handler on_conflict,
    void *context
)
{
    struct stat source_info;
    struct stat destination_info;

    if (lstat(src, &source_info) < 0) {
        return -1;
    }
    if (!S_ISFIFO(source_info.st_mode) &&
        !S_ISCHR(source_info.st_mode) &&
        !S_ISBLK(source_info.st_mode)) {
        errno = ENOTSUP;
        return -1;
    }

    if (lstat(dst, &destination_info) < 0) {
        if (errno == ENOENT) {
            return copy_path(src, dst);
        }
        return -1;
    }

    if (S_ISDIR(destination_info.st_mode)) {
        errno = EISDIR;
        return -1;
    }
    if (source_info.st_dev == destination_info.st_dev &&
        source_info.st_ino == destination_info.st_ino) {
        errno = EINVAL;
        return -1;
    }

    copy_conflict_action action = ask_conflict(src, dst, on_conflict, context);
    if (action == COPY_CONFLICT_SKIP) {
        return 0;
    }
    if (action != COPY_CONFLICT_OVERWRITE) {
        errno = ECANCELED;
        return -1;
    }

    if (unlink(dst) < 0) {
        return -1;
    }
    return copy_path(src, dst);
}

static int merge_existing_directory(
    const char *src,
    const char *dst,
    copy_conflict_handler on_conflict,
    void *context
)
{
    struct stat source_info;
    struct stat destination_info;

    if (lstat(src, &source_info) < 0) {
        return -1;
    }
    if (!S_ISDIR(source_info.st_mode)) {
        errno = ENOTDIR;
        return -1;
    }

    if (lstat(dst, &destination_info) < 0) {
        return -1;
    }
    if (!S_ISDIR(destination_info.st_mode)) {
        errno = ENOTDIR;
        return -1;
    }

    if (validate_merge_paths(src, dst) < 0) {
        return -1;
    }

    DIR *directory = opendir(src);
    if (directory == NULL) {
        return -1;
    }

    int saved_errno = 0;

    for (;;) {
        errno = 0;
        struct dirent *entry = readdir(directory);

        if (entry == NULL) {
            if (errno != 0) {
                saved_errno = errno;
            }
            break;
        }

        if (strcmp(entry->d_name, ".") == 0 ||
            strcmp(entry->d_name, "..") == 0) {
            continue;
        }

        char *source_child = join_path(src, entry->d_name);
        char *destination_child = join_path(dst, entry->d_name);

        if (source_child == NULL || destination_child == NULL) {
            saved_errno = errno;
            free(source_child);
            free(destination_child);
            break;
        }

        struct stat child_source_info;
        struct stat child_destination_info;

        if (lstat(source_child, &child_source_info) < 0) {
            saved_errno = errno;
        } else if (!S_ISREG(child_source_info.st_mode) &&
                   !S_ISDIR(child_source_info.st_mode) &&
                   !S_ISLNK(child_source_info.st_mode) &&
                   !S_ISFIFO(child_source_info.st_mode) &&
                   !S_ISCHR(child_source_info.st_mode) &&
                   !S_ISBLK(child_source_info.st_mode)) {
            saved_errno = ENOTSUP;
        } else if (lstat(destination_child, &child_destination_info) < 0) {
            if (errno != ENOENT) {
                saved_errno = errno;
            } else if (S_ISDIR(child_source_info.st_mode)) {
                if (copy_directory(source_child, destination_child) < 0) {
                    saved_errno = errno;
                }
            } else if (S_ISLNK(child_source_info.st_mode)) {
                if (copy_symlink(source_child, destination_child) < 0) {
                    saved_errno = errno;
                }
            } else if (copy_path(source_child, destination_child) < 0) {
                saved_errno = errno;
            }
        } else if (S_ISDIR(child_source_info.st_mode) &&
                   S_ISDIR(child_destination_info.st_mode)) {
            if (merge_existing_directory(
                    source_child,
                    destination_child,
                    on_conflict,
                    context
                ) < 0) {
                saved_errno = errno;
            }
        } else if (S_ISREG(child_source_info.st_mode) &&
                   S_ISREG(child_destination_info.st_mode)) {
            if (copy_regular_file_interactive(
                    source_child,
                    destination_child,
                    on_conflict,
                    context
                ) < 0) {
                saved_errno = errno;
            }
        } else if (S_ISLNK(child_source_info.st_mode)) {
            if (S_ISDIR(child_destination_info.st_mode)) {
                saved_errno = EISDIR;
            } else if (copy_symlink_interactive(
                           source_child,
                           destination_child,
                           on_conflict,
                           context
                       ) < 0) {
                saved_errno = errno;
            }
        } else if (S_ISDIR(child_source_info.st_mode)) {
            saved_errno = ENOTDIR;
        } else if (S_ISFIFO(child_source_info.st_mode) ||
                   S_ISCHR(child_source_info.st_mode) ||
                   S_ISBLK(child_source_info.st_mode)) {
            if (copy_special_interactive(
                    source_child,
                    destination_child,
                    on_conflict,
                    context
                ) < 0) {
                saved_errno = errno;
            }
        } else {
            saved_errno = EISDIR;
        }

        free(source_child);
        free(destination_child);

        if (saved_errno != 0) {
            break;
        }
    }

    if (closedir(directory) < 0 && saved_errno == 0) {
        saved_errno = errno;
    }

    if (saved_errno == 0) {
        struct timespec source_times[2] = {
            source_info.st_atim,
            source_info.st_mtim
        };
        if (utimensat(AT_FDCWD, dst, source_times, 0) < 0) {
            saved_errno = errno;
        }
    }

    if (saved_errno != 0) {
        errno = saved_errno;
        return -1;
    }

    return 0;
}

static const char *path_basename(const char *path)
{
    size_t length = strlen(path);

    while (length > 1 && path[length - 1] == '/') {
        length--;
    }

    size_t start = length;
    while (start > 0 && path[start - 1] != '/') {
        start--;
    }

    if (start == length) {
        return NULL;
    }
    if (start == 0) {
        return path;
    }

    return path + start;
}

int copy_path_interactive(
    const char *src,
    const char *dst,
    copy_conflict_handler on_conflict,
    void *context
)
{
    if (src == NULL || src[0] == '\0' ||
        dst == NULL || dst[0] == '\0') {
        errno = EINVAL;
        return -1;
    }

    struct stat source_info;
    if (lstat(src, &source_info) < 0) {
        return -1;
    }

    if (S_ISLNK(source_info.st_mode)) {
        struct stat destination_info;

        if (lstat(dst, &destination_info) == 0 &&
            S_ISDIR(destination_info.st_mode)) {
            const char *base_name = path_basename(src);
            if (base_name == NULL || base_name[0] == '\0') {
                errno = EINVAL;
                return -1;
            }

            char *destination_link = join_path(dst, base_name);
            if (destination_link == NULL) {
                return -1;
            }

            int result = copy_symlink_interactive(
                src,
                destination_link,
                on_conflict,
                context
            );
            int saved_errno = errno;
            free(destination_link);
            errno = saved_errno;
            return result;
        }

        if (lstat(dst, &destination_info) < 0 && errno != ENOENT) {
            return -1;
        }

        return copy_symlink_interactive(src, dst, on_conflict, context);
    }

    if (S_ISREG(source_info.st_mode)) {
        struct stat destination_info;

        if (lstat(dst, &destination_info) == 0 &&
            S_ISDIR(destination_info.st_mode)) {
            const char *base_name = path_basename(src);
            if (base_name == NULL || base_name[0] == '\0') {
                errno = EINVAL;
                return -1;
            }

            char *destination_file = join_path(dst, base_name);
            if (destination_file == NULL) {
                return -1;
            }

            int result = copy_regular_file_interactive(
                src,
                destination_file,
                on_conflict,
                context
            );
            int saved_errno = errno;
            free(destination_file);
            errno = saved_errno;
            return result;
        }

        if (lstat(dst, &destination_info) < 0 && errno != ENOENT) {
            return -1;
        }

        return copy_regular_file_interactive(
            src,
            dst,
            on_conflict,
            context
        );
    }

    if (S_ISDIR(source_info.st_mode)) {
        char *source_real = realpath(src, NULL);
        if (source_real == NULL) {
            return -1;
        }

        if (strcmp(source_real, "/") == 0) {
            free(source_real);
            errno = EINVAL;
            return -1;
        }

        struct stat destination_info;
        if (lstat(dst, &destination_info) < 0) {
            int saved_errno = errno;
            free(source_real);
            if (saved_errno == ENOENT) {
                return copy_directory(src, dst);
            }
            errno = saved_errno;
            return -1;
        }

        if (!S_ISDIR(destination_info.st_mode)) {
            free(source_real);
            errno = ENOTDIR;
            return -1;
        }

        const char *base_name = strrchr(source_real, '/');
        base_name = base_name == NULL ? source_real : base_name + 1;
        if (base_name[0] == '\0') {
            free(source_real);
            errno = EINVAL;
            return -1;
        }

        char *target_directory = join_path(dst, base_name);
        free(source_real);
        if (target_directory == NULL) {
            return -1;
        }

        struct stat target_info;
        if (lstat(target_directory, &target_info) < 0) {
            int saved_errno = errno;
            if (saved_errno == ENOENT) {
                int result = copy_directory(src, target_directory);
                saved_errno = errno;
                free(target_directory);
                errno = saved_errno;
                return result;
            }

            free(target_directory);
            errno = saved_errno;
            return -1;
        }

        if (!S_ISDIR(target_info.st_mode)) {
            free(target_directory);
            errno = ENOTDIR;
            return -1;
        }

        int result = merge_existing_directory(
            src,
            target_directory,
            on_conflict,
            context
        );
        int saved_errno = errno;
        free(target_directory);
        errno = saved_errno;
        return result;
    }

    if (S_ISFIFO(source_info.st_mode) ||
        S_ISCHR(source_info.st_mode) ||
        S_ISBLK(source_info.st_mode)) {
        struct stat destination_info;
        int destination_status = lstat(dst, &destination_info);
        if (destination_status == 0 && S_ISDIR(destination_info.st_mode)) {
            const char *base_name = path_basename(src);
            if (base_name == NULL || base_name[0] == '\0') {
                errno = EINVAL;
                return -1;
            }
            char *destination_special = join_path(dst, base_name);
            if (destination_special == NULL) {
                return -1;
            }
            int result = copy_special_interactive(
                src, destination_special, on_conflict, context);
            int saved_errno = errno;
            free(destination_special);
            errno = saved_errno;
            return result;
        }
        if (destination_status < 0 && errno != ENOENT) {
            return -1;
        }
        return copy_special_interactive(src, dst, on_conflict, context);
    }

    errno = ENOTSUP;
    return -1;
}
