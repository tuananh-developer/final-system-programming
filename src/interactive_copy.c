#define _POSIX_C_SOURCE 200809L
#define _XOPEN_SOURCE 700

#include "copy.h"

#include <dirent.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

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
    size_t pos = parent_len;

    if (separator != 0) {
        result[pos++] = '/';
    }

    memcpy(result + pos, name, name_len);
    result[pos + name_len] = '\0';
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

int copy_file_overwrite(const char *src, const char *dst)
{
    if (src == NULL || dst == NULL) {
        errno = EINVAL;
        return -1;
    }

    struct stat source_info;
    struct stat destination_info;

    if (lstat(src, &source_info) < 0) {
        return -1;
    }
    if (!S_ISREG(source_info.st_mode)) {
        errno = ENOTSUP;
        return -1;
    }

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

    if (source_info.st_dev == destination_info.st_dev &&
        source_info.st_ino == destination_info.st_ino) {
        errno = EINVAL;
        return -1;
    }

    const char suffix[] = ".fsp-backup-XXXXXX";
    const char *slash = strrchr(dst, '/');
    size_t prefix_len = slash == NULL ? 0U : (size_t)(slash - dst) + 1U;

    if (prefix_len > SIZE_MAX - sizeof(suffix)) {
        errno = ENAMETOOLONG;
        return -1;
    }

    char *backup_path = malloc(prefix_len + sizeof(suffix));
    if (backup_path == NULL) {
        return -1;
    }

    if (prefix_len != 0) {
        memcpy(backup_path, dst, prefix_len);
    }
    memcpy(backup_path + prefix_len, suffix, sizeof(suffix));

    int backup_fd = mkstemp(backup_path);
    if (backup_fd < 0) {
        int saved_errno = errno;
        free(backup_path);
        errno = saved_errno;
        return -1;
    }

    if (close(backup_fd) < 0) {
        int saved_errno = errno;
        (void)unlink(backup_path);
        free(backup_path);
        errno = saved_errno;
        return -1;
    }

    if (rename(dst, backup_path) < 0) {
        int saved_errno = errno;
        (void)unlink(backup_path);
        free(backup_path);
        errno = saved_errno;
        return -1;
    }

    struct stat moved_info;
    if (lstat(backup_path, &moved_info) < 0) {
        int saved_errno = errno;
        (void)rename(backup_path, dst);
        free(backup_path);
        errno = saved_errno;
        return -1;
    }
    if (moved_info.st_dev != destination_info.st_dev ||
        moved_info.st_ino != destination_info.st_ino) {
        (void)rename(backup_path, dst);
        free(backup_path);
        errno = EBUSY;
        return -1;
    }

    if (copy_file(src, dst) < 0) {
        int saved_errno = errno;
        (void)unlink(dst);

        if (rename(backup_path, dst) < 0) {
            int restore_errno = errno;
            free(backup_path);
            errno = restore_errno;
            return -1;
        }

        free(backup_path);
        errno = saved_errno;
        return -1;
    }

    if (unlink(backup_path) < 0) {
        int saved_errno = errno;
        free(backup_path);
        errno = saved_errno;
        return -1;
    }

    free(backup_path);
    return 0;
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
                   !S_ISDIR(child_source_info.st_mode)) {
            saved_errno = ENOTSUP;
        } else if (lstat(destination_child, &child_destination_info) < 0) {
            if (errno != ENOENT) {
                saved_errno = errno;
            } else if (S_ISDIR(child_source_info.st_mode)) {
                if (copy_directory(source_child, destination_child) < 0) {
                    saved_errno = errno;
                }
            } else if (copy_file(source_child, destination_child) < 0) {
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
        } else if (S_ISDIR(child_source_info.st_mode)) {
            saved_errno = ENOTDIR;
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

    if (saved_errno != 0) {
        errno = saved_errno;
        return -1;
    }

    return 0;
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

    if (S_ISREG(source_info.st_mode)) {
        struct stat destination_info;

        if (lstat(dst, &destination_info) == 0 &&
            S_ISDIR(destination_info.st_mode)) {
            const char *base_name = strrchr(src, '/');
            base_name = base_name == NULL ? src : base_name + 1;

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
        struct stat destination_info;

        if (lstat(dst, &destination_info) < 0) {
            if (errno == ENOENT) {
                return copy_directory(src, dst);
            }
            return -1;
        }

        if (!S_ISDIR(destination_info.st_mode)) {
            errno = ENOTDIR;
            return -1;
        }

        return merge_existing_directory(
            src,
            dst,
            on_conflict,
            context
        );
    }

    errno = ENOTSUP;
    return -1;
}
