#define _POSIX_C_SOURCE 200809L
#define _XOPEN_SOURCE 700

#include "metadata.h"

#include <dirent.h>
#include <errno.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#ifdef __linux__
#include <sys/xattr.h>
#endif

typedef struct hardlink_entry {
    dev_t device;
    ino_t inode;
    char *destination;
    struct hardlink_entry *next;
} hardlink_entry;

static hardlink_entry *hardlinks;

void preserve_metadata_reset(void)
{
    while (hardlinks != NULL) {
        hardlink_entry *next = hardlinks->next;
        free(hardlinks->destination);
        free(hardlinks);
        hardlinks = next;
    }
}

static char *join_path(const char *parent, const char *name)
{
    size_t parent_length = strlen(parent);
    size_t name_length = strlen(name);
    size_t separator = parent_length > 0 && parent[parent_length - 1] != '/' ? 1U : 0U;

    if (parent_length > SIZE_MAX - separator - name_length - 1) {
        errno = ENAMETOOLONG;
        return NULL;
    }

    size_t length = parent_length + separator + name_length + 1;
    char *result = malloc(length);
    if (result == NULL) {
        return NULL;
    }
    memcpy(result, parent, parent_length);
    size_t offset = parent_length;
    if (separator != 0) {
        result[offset++] = '/';
    }
    memcpy(result + offset, name, name_length);
    result[offset + name_length] = '\0';
    return result;
}

/* Returns 1 when dst was replaced by a hard link to an earlier copy. */
static int preserve_hardlink(const char *dst, const struct stat *source_info)
{
    if (!S_ISREG(source_info->st_mode) || source_info->st_nlink < 2) {
        return 0;
    }

    for (hardlink_entry *entry = hardlinks; entry != NULL; entry = entry->next) {
        if (entry->device == source_info->st_dev &&
            entry->inode == source_info->st_ino) {
            /* The same source operand may be repeated with the same output path. */
            if (strcmp(entry->destination, dst) == 0) {
                return 1;
            }

            struct stat destination_info;
            if (lstat(dst, &destination_info) == 0) {
                if (!S_ISREG(destination_info.st_mode)) {
                    errno = EINVAL;
                    return -1;
                }
                if (unlink(dst) < 0) {
                    return -1;
                }
            } else if (errno != ENOENT) {
                return -1;
            }
            if (link(entry->destination, dst) < 0) {
                return -1;
            }
            return 1;
        }
    }

    hardlink_entry *entry = calloc(1, sizeof(*entry));
    if (entry == NULL) {
        return -1;
    }
    entry->destination = strdup(dst);
    if (entry->destination == NULL) {
        free(entry);
        return -1;
    }
    entry->device = source_info->st_dev;
    entry->inode = source_info->st_ino;
    entry->next = hardlinks;
    hardlinks = entry;
    return 0;
}

#ifdef __linux__
static int xattr_list_contains(const char *list, size_t list_size,
                               const char *wanted)
{
    size_t offset = 0;
    while (offset < list_size) {
        size_t remaining = list_size - offset;
        size_t length = strnlen(list + offset, remaining);
        if (length == remaining) {
            errno = EIO;
            return -1;
        }
        if (strcmp(list + offset, wanted) == 0) {
            return 1;
        }
        offset += length + 1;
    }
    return 0;
}

static int copy_xattrs(const char *src, const char *dst)
{
    ssize_t source_bytes = llistxattr(src, NULL, 0);
    if (source_bytes < 0) {
        return -1;
    }
    ssize_t destination_bytes = llistxattr(dst, NULL, 0);
    if (destination_bytes < 0) {
        return -1;
    }

    char *source_names = source_bytes == 0 ? NULL : malloc((size_t)source_bytes);
    char *destination_names =
        destination_bytes == 0 ? NULL : malloc((size_t)destination_bytes);
    if ((source_bytes > 0 && source_names == NULL) ||
        (destination_bytes > 0 && destination_names == NULL)) {
        free(source_names);
        free(destination_names);
        return -1;
    }

    if (source_bytes > 0) {
        source_bytes = llistxattr(src, source_names, (size_t)source_bytes);
        if (source_bytes < 0) {
            int saved_errno = errno;
            free(source_names);
            free(destination_names);
            errno = saved_errno;
            return -1;
        }
    }
    if (destination_bytes > 0) {
        destination_bytes = llistxattr(
            dst, destination_names, (size_t)destination_bytes);
        if (destination_bytes < 0) {
            int saved_errno = errno;
            free(source_names);
            free(destination_names);
            errno = saved_errno;
            return -1;
        }
    }

    /* Archive semantics require the destination attribute set to match source. */
    ssize_t offset = 0;
    while (offset < destination_bytes) {
        size_t remaining = (size_t)(destination_bytes - offset);
        size_t length = strnlen(destination_names + offset, remaining);
        if (length == remaining) {
            free(source_names);
            free(destination_names);
            errno = EIO;
            return -1;
        }

        const char *name = destination_names + offset;
        int present = xattr_list_contains(
            source_names, (size_t)source_bytes, name);
        if (present < 0) {
            int saved_errno = errno;
            free(source_names);
            free(destination_names);
            errno = saved_errno;
            return -1;
        }
        if (!present && lremovexattr(dst, name) < 0) {
            int saved_errno = errno;
            free(source_names);
            free(destination_names);
            errno = saved_errno;
            return -1;
        }
        offset += (ssize_t)length + 1;
    }

    free(destination_names);

    offset = 0;
    while (offset < source_bytes) {
        size_t remaining = (size_t)(source_bytes - offset);
        size_t name_length = strnlen(source_names + offset, remaining);
        if (name_length == remaining) {
            free(source_names);
            errno = EIO;
            return -1;
        }

        const char *name = source_names + offset;
        ssize_t value_length = lgetxattr(src, name, NULL, 0);
        if (value_length < 0) {
            int saved_errno = errno;
            free(source_names);
            errno = saved_errno;
            return -1;
        }

        void *value = value_length == 0 ? NULL : malloc((size_t)value_length);
        if (value_length > 0 && value == NULL) {
            free(source_names);
            return -1;
        }
        if (value_length > 0 &&
            lgetxattr(src, name, value, (size_t)value_length) != value_length) {
            int saved_errno = errno == 0 ? EIO : errno;
            free(value);
            free(source_names);
            errno = saved_errno;
            return -1;
        }
        if (lsetxattr(dst, name, value, (size_t)value_length, 0) < 0) {
            int saved_errno = errno;
            free(value);
            free(source_names);
            errno = saved_errno;
            return -1;
        }

        free(value);
        offset += (ssize_t)name_length + 1;
    }

    free(source_names);
    return 0;
}
#else
static int copy_xattrs(const char *src, const char *dst)
{
    (void)src;
    (void)dst;
    errno = ENOTSUP;
    return -1;
}
#endif

static int apply_metadata(const char *src, const char *dst,
                          const struct stat *source_info)
{
    struct stat destination_info;
    if (lstat(dst, &destination_info) < 0) {
        return -1;
    }

    if (source_info->st_uid != destination_info.st_uid ||
        source_info->st_gid != destination_info.st_gid) {
        if (lchown(dst, source_info->st_uid, source_info->st_gid) < 0) {
            return -1;
        }
    }

    if (copy_xattrs(src, dst) < 0) {
        return -1;
    }

    if (!S_ISLNK(source_info->st_mode) &&
        chmod(dst, source_info->st_mode & 07777) < 0) {
        return -1;
    }

    return 0;
}

static int preserve_node(const char *src, const char *dst)
{
    struct stat source_info;
    if (lstat(src, &source_info) < 0) {
        return -1;
    }

    int hardlink_status = preserve_hardlink(dst, &source_info);
    if (hardlink_status < 0) {
        return -1;
    }
    if (hardlink_status > 0) {
        return 0;
    }

    if (S_ISDIR(source_info.st_mode)) {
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

            if (preserve_node(source_child, destination_child) < 0) {
                saved_errno = errno;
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
    }

    return apply_metadata(src, dst, &source_info);
}

int preserve_metadata_tree(const char *src, const char *dst)
{
    if (src == NULL || dst == NULL) {
        errno = EINVAL;
        return -1;
    }
    return preserve_node(src, dst);
}
