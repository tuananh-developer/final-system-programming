#define _DEFAULT_SOURCE
#define _POSIX_C_SOURCE 200809L
#define _XOPEN_SOURCE 700

#include "copy.h"

#include <dirent.h>
#include <fcntl.h>
#include <errno.h>
#include <libgen.h>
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

/*
 * Read a symbolic link without following it. readlink() does not append a
 * terminator, and st_size is only an initial capacity hint, so grow as needed.
 */
static int get_symlink_target(
    const char *path,
    const struct stat *link_info,
    char **target_out
)
{
    size_t capacity = 128;

    if (link_info->st_size > 0 &&
        (uintmax_t)link_info->st_size < (uintmax_t)SIZE_MAX) {
        size_t hinted = (size_t)link_info->st_size + 1;
        if (hinted > capacity) {
            capacity = hinted;
        }
    }

    for (;;) {
        if (capacity == SIZE_MAX) {
            errno = ENAMETOOLONG;
            return -1;
        }

        char *buffer = malloc(capacity + 1);
        if (buffer == NULL) {
            return -1;
        }

        ssize_t length = readlink(path, buffer, capacity);
        if (length < 0) {
            int saved_errno = errno;
            free(buffer);
            errno = saved_errno;
            return -1;
        }

        if ((size_t)length < capacity) {
            buffer[length] = '\0';
            *target_out = buffer;
            return 0;
        }

        free(buffer);
        if (capacity > SIZE_MAX / 2) {
            errno = ENAMETOOLONG;
            return -1;
        }
        capacity *= 2;
    }
}

/* Create a copy of the link object itself; never dereference its target. */
static int create_symlink_copy(
    const char *src,
    const char *dst,
    const struct stat *source_info
)
{
    char *target = NULL;
    if (get_symlink_target(src, source_info, &target) < 0) {
        return -1;
    }

    if (symlink(target, dst) < 0) {
        int saved_errno = errno;
        free(target);
        errno = saved_errno;
        return -1;
    }
    free(target);

    struct timespec times[2] = {
        source_info->st_atim,
        source_info->st_mtim
    };
    if (utimensat(AT_FDCWD, dst, times, AT_SYMLINK_NOFOLLOW) < 0) {
        int saved_errno = errno;
        (void)unlink(dst);
        errno = saved_errno;
        return -1;
    }

    return 0;
}

int copy_symlink(const char *src, const char *dst)
{
    if (src == NULL || dst == NULL) {
        errno = EINVAL;
        return -1;
    }

    struct stat source_info;
    if (lstat(src, &source_info) < 0) {
        return -1;
    }
    if (!S_ISLNK(source_info.st_mode)) {
        errno = EINVAL;
        return -1;
    }

    struct stat destination_info;
    if (lstat(dst, &destination_info) == 0) {
        errno = EEXIST;
        return -1;
    }
    if (errno != ENOENT) {
        return -1;
    }

    return create_symlink_copy(src, dst, &source_info);
}

static char *make_temporary_sibling(const char *path)
{
    char *path_copy = strdup(path);
    if (path_copy == NULL) {
        return NULL;
    }

    char *template_path = join_path(dirname(path_copy), ".fsp-link-XXXXXX");
    free(path_copy);
    if (template_path == NULL) {
        return NULL;
    }

    int fd = mkstemp(template_path);
    if (fd < 0) {
        int saved_errno = errno;
        free(template_path);
        errno = saved_errno;
        return NULL;
    }

    if (close(fd) < 0 || unlink(template_path) < 0) {
        int saved_errno = errno;
        (void)unlink(template_path);
        free(template_path);
        errno = saved_errno;
        return NULL;
    }

    return template_path;
}

/*
 * Replace a non-directory destination with a symlink using a temporary
 * sibling and rename(), so the old destination remains until the new link
 * has been created successfully.
 */
int copy_symlink_overwrite(const char *src, const char *dst)
{
    if (src == NULL || dst == NULL) {
        errno = EINVAL;
        return -1;
    }

    struct stat source_info;
    if (lstat(src, &source_info) < 0) {
        return -1;
    }
    if (!S_ISLNK(source_info.st_mode)) {
        errno = EINVAL;
        return -1;
    }

    struct stat destination_info;
    if (lstat(dst, &destination_info) == 0) {
        if (S_ISDIR(destination_info.st_mode)) {
            errno = EISDIR;
            return -1;
        }
        if (!S_ISREG(destination_info.st_mode) &&
            !S_ISLNK(destination_info.st_mode)) {
            errno = ENOTSUP;
            return -1;
        }
        if (source_info.st_dev == destination_info.st_dev &&
            source_info.st_ino == destination_info.st_ino) {
            errno = EINVAL;
            return -1;
        }
    } else if (errno != ENOENT) {
        return -1;
    }

    char *temporary_path = make_temporary_sibling(dst);
    if (temporary_path == NULL) {
        return -1;
    }

    if (create_symlink_copy(src, temporary_path, &source_info) < 0) {
        int saved_errno = errno;
        free(temporary_path);
        errno = saved_errno;
        return -1;
    }

    if (rename(temporary_path, dst) < 0) {
        int saved_errno = errno;
        (void)unlink(temporary_path);
        free(temporary_path);
        errno = saved_errno;
        return -1;
    }

    free(temporary_path);
    return 0;
}

/*
 * Remove a tree created by copy_directory(). lstat() is intentional:
 * symbolic links are unlinked rather than followed during rollback.
 * Continue best-effort cleanup after an individual child fails, while
 * preserving the first cleanup error for the caller.
 */
static int remove_tree(const char *path)
{
    struct stat info;

    if (lstat(path, &info) < 0) {
        if (errno == ENOENT) {
            return 0;
        }
        return -1;
    }

    if (!S_ISDIR(info.st_mode)) {
        if (unlink(path) < 0 && errno != ENOENT) {
            return -1;
        }
        return 0;
    }

    /* A copied subdirectory may already have restrictive source permissions. */
    (void)chmod(path, 0700);

    DIR *dir = opendir(path);
    if (dir == NULL) {
        return -1;
    }

    int saved_errno = 0;

    for (;;) {
        errno = 0;
        struct dirent *entry = readdir(dir);

        if (entry == NULL) {
            if (errno != 0 && saved_errno == 0) {
                saved_errno = errno;
            }
            break;
        }

        if (strcmp(entry->d_name, ".") == 0 ||
            strcmp(entry->d_name, "..") == 0) {
            continue;
        }

        char *child = join_path(path, entry->d_name);
        if (child == NULL) {
            if (saved_errno == 0) {
                saved_errno = errno;
            }
            continue;
        }

        if (remove_tree(child) < 0 && saved_errno == 0) {
            saved_errno = errno;
        }

        free(child);
    }

    if (closedir(dir) < 0 && saved_errno == 0) {
        saved_errno = errno;
    }

    if (rmdir(path) < 0 && errno != ENOENT && saved_errno == 0) {
        saved_errno = errno;
    }

    if (saved_errno != 0) {
        errno = saved_errno;
        return -1;
    }

    return 0;
}

static int validate_destination(const char *src, const char *dst)
{
    char *source_real = realpath(src, NULL);

    if (source_real == NULL) {
        return -1;
    }

    /* Avoid copying the entire filesystem root. */
    if (strcmp(source_real, "/") == 0) {
        free(source_real);
        errno = EINVAL;
        return -1;
    }

    struct stat info;

    if (lstat(dst, &info) == 0) {
        free(source_real);
        errno = EEXIST;
        return -1;
    }

    if (errno != ENOENT) {
        int saved_errno = errno;
        free(source_real);
        errno = saved_errno;
        return -1;
    }

    char *dst_for_dir = strdup(dst);
    char *dst_for_base = strdup(dst);

    if (dst_for_dir == NULL || dst_for_base == NULL) {
        int saved_errno = errno;
        free(dst_for_dir);
        free(dst_for_base);
        free(source_real);
        errno = saved_errno;
        return -1;
    }

    char *parent = dirname(dst_for_dir);
    char *base = basename(dst_for_base);

    char *parent_real = realpath(parent, NULL);

    if (parent_real == NULL) {
        int saved_errno = errno;
        free(dst_for_dir);
        free(dst_for_base);
        free(source_real);
        errno = saved_errno;
        return -1;
    }

    char *destination_real = join_path(parent_real, base);

    free(parent_real);
    free(dst_for_dir);
    free(dst_for_base);

    if (destination_real == NULL) {
        free(source_real);
        return -1;
    }

    size_t source_len = strlen(source_real);

    int is_same = strcmp(source_real, destination_real) == 0;

    int is_inside =
        strncmp(source_real, destination_real, source_len) == 0 &&
        destination_real[source_len] == '/';

    free(source_real);
    free(destination_real);

    if (is_same || is_inside) {
        errno = EINVAL;
        return -1;
    }

    return 0;
}

int copy_path(const char *src, const char *dst)
{
    if (src == NULL || src[0] == '\0' ||
        dst == NULL || dst[0] == '\0') {
        errno = EINVAL;
        return -1;
    }

    struct stat info;

    if (lstat(src, &info) < 0) {
        return -1;
    }

    if (S_ISREG(info.st_mode)) {
        return copy_file(src, dst);
    }

    if (S_ISDIR(info.st_mode)) {
        return copy_directory(src, dst);
    }

    if (S_ISLNK(info.st_mode)) {
        return copy_symlink(src, dst);
    }

    if (S_ISFIFO(info.st_mode)) {
        if (mkfifo(dst, info.st_mode & 07777) < 0) {
            return -1;
        }
    } else if (S_ISCHR(info.st_mode) || S_ISBLK(info.st_mode)) {
        if (mknod(dst, info.st_mode, info.st_rdev) < 0) {
            return -1;
        }
    } else {
        /* A live UNIX-domain socket is an endpoint, not a copyable node. */
        errno = ENOTSUP;
        return -1;
    }

    struct timespec special_times[2] = {
        info.st_atim,
        info.st_mtim
    };
    if (utimensat(AT_FDCWD, dst, special_times, AT_SYMLINK_NOFOLLOW) < 0) {
        int saved_errno = errno;
        (void)unlink(dst);
        errno = saved_errno;
        return -1;
    }

    return 0;
}

int copy_directory(const char *src, const char *dst)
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

    if (!S_ISDIR(source_info.st_mode)) {
        errno = ENOTDIR;
        return -1;
    }

    if (validate_destination(src, dst) < 0) {
        return -1;
    }

    /* Create the destination with temporary owner permissions. */
    if (mkdir(dst, 0700) < 0) {
        return -1;
    }

    DIR *dir = opendir(src);

    if (dir == NULL) {
        int saved_errno = errno;
        (void)rmdir(dst);
        errno = saved_errno;
        return -1;
    }

    int saved_errno = 0;

    while (1) {
        errno = 0;

        struct dirent *entry = readdir(dir);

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

        char *src_child = join_path(src, entry->d_name);
        char *dst_child = join_path(dst, entry->d_name);

        if (src_child == NULL || dst_child == NULL) {
            saved_errno = errno;

            free(src_child);
            free(dst_child);
            break;
        }

        if (copy_path(src_child, dst_child) < 0) {
            saved_errno = errno;

            free(src_child);
            free(dst_child);
            break;
        }

        free(src_child);
        free(dst_child);
    }

    if (closedir(dir) < 0 && saved_errno == 0) {
        saved_errno = errno;
    }

    if (saved_errno == 0 &&
        chmod(dst, source_info.st_mode & 0777) < 0) {
        saved_errno = errno;
    }

    if (saved_errno == 0) {
        struct timespec times[2] = {
            source_info.st_atim,
            source_info.st_mtim
        };
        if (utimensat(AT_FDCWD, dst, times, 0) < 0) {
            saved_errno = errno;
        }
    }

    if (saved_errno != 0) {
        int copy_errno = saved_errno;

        /* Roll back every entry created under this destination, best effort. */
        (void)remove_tree(dst);

        /* Cleanup must not hide the I/O or traversal error that caused failure. */
        errno = copy_errno;
        return -1;
    }

    return 0;
}
