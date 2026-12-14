#define _POSIX_C_SOURCE 200809L
#define _XOPEN_SOURCE 700
#include "copy.h"
#include <dirent.h>
#include <fcntl.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

typedef struct {
    copy_conflict_action action;
    int calls;
} conflict_state;

typedef enum {
    MERGE_FAULT_NONE = 0,
    MERGE_FAULT_READ_AFTER_TRUNCATE,
    MERGE_FAULT_WRITE_AFTER_TRUNCATE,
    MERGE_FAULT_FSYNC_AFTER_TRUNCATE,
    MERGE_FAULT_RESTORE_WRITE
} merge_fault_mode_t;

static merge_fault_mode_t g_fault_mode = MERGE_FAULT_NONE;
static int g_destination_truncated = 0;
static int g_write_after_truncate_calls = 0;
static int g_fsync_after_truncate_calls = 0;

#ifdef COPY_TEST_WRAP_SYSCALLS
ssize_t __real_read(int fd, void *buf, size_t count);
ssize_t __real_write(int fd, const void *buf, size_t count);
int __real_fsync(int fd);
int __real_ftruncate(int fd, off_t length);

ssize_t __wrap_read(int fd, void *buf, size_t count)
{
    if (g_fault_mode == MERGE_FAULT_READ_AFTER_TRUNCATE &&
        g_destination_truncated) {
        g_fault_mode = MERGE_FAULT_NONE;
        errno = EIO;
        return -1;
    }
    return __real_read(fd, buf, count);
}

ssize_t __wrap_write(int fd, const void *buf, size_t count)
{
    if (g_destination_truncated) {
        g_write_after_truncate_calls++;
        if (g_fault_mode == MERGE_FAULT_WRITE_AFTER_TRUNCATE &&
            g_write_after_truncate_calls == 1) {
            g_fault_mode = MERGE_FAULT_NONE;
            errno = EIO;
            return -1;
        }
        if (g_fault_mode == MERGE_FAULT_RESTORE_WRITE) {
            if (g_write_after_truncate_calls == 1) {
                errno = EIO;
                return -1;
            }
            if (g_write_after_truncate_calls == 2) {
                g_fault_mode = MERGE_FAULT_NONE;
                errno = ENOSPC;
                return -1;
            }
        }
    }
    return __real_write(fd, buf, count);
}

int __wrap_fsync(int fd)
{
    if (g_destination_truncated) {
        g_fsync_after_truncate_calls++;
        if (g_fault_mode == MERGE_FAULT_FSYNC_AFTER_TRUNCATE &&
            g_fsync_after_truncate_calls == 1) {
            g_fault_mode = MERGE_FAULT_NONE;
            errno = EIO;
            return -1;
        }
    }
    return __real_fsync(fd);
}

int __wrap_ftruncate(int fd, off_t length)
{
    int result = __real_ftruncate(fd, length);
    if (result == 0 && length == 0 && g_fault_mode != MERGE_FAULT_NONE &&
        !g_destination_truncated) {
        g_destination_truncated = 1;
        g_write_after_truncate_calls = 0;
        g_fsync_after_truncate_calls = 0;
    }
    return result;
}
#endif

static void reset_fault_state(void)
{
    g_fault_mode = MERGE_FAULT_NONE;
    g_destination_truncated = 0;
    g_write_after_truncate_calls = 0;
    g_fsync_after_truncate_calls = 0;
}

static int make_path(char *out, size_t size, const char *parent, const char *name)
{
    int written = snprintf(out, size, "%s/%s", parent, name);
    return written >= 0 && (size_t)written < size ? 0 : -1;
}

static int write_text(const char *path, const char *value)
{
    FILE *file = fopen(path, "wb");
    if (file == NULL) {
        return -1;
    }
    size_t length = strlen(value);
    int result = fwrite(value, 1, length, file) == length ? 0 : -1;
    if (fclose(file) != 0) {
        result = -1;
    }
    return result;
}

static int has_text(const char *path, const char *expected)
{
    char buffer[512];
    FILE *file = fopen(path, "rb");
    if (file == NULL) {
        return 0;
    }
    size_t length = fread(buffer, 1, sizeof(buffer), file);
    int read_error = ferror(file);
    int close_error = fclose(file);
    size_t expected_length = strlen(expected);
    return !read_error && close_error == 0 &&
           length == expected_length &&
           memcmp(buffer, expected, expected_length) == 0;
}

static int remove_tree(const char *path)
{
    struct stat info;
    if (lstat(path, &info) < 0) {
        return errno == ENOENT ? 0 : -1;
    }
    if (!S_ISDIR(info.st_mode)) {
        return unlink(path);
    }
    DIR *directory = opendir(path);
    if (directory == NULL) {
        return -1;
    }
    int result = 0;
    for (;;) {
        errno = 0;
        struct dirent *entry = readdir(directory);
        if (entry == NULL) {
            if (errno != 0) {
                result = -1;
            }
            break;
        }
        if (strcmp(entry->d_name, ".") == 0 ||
            strcmp(entry->d_name, "..") == 0) {
            continue;
        }
        char child[4096];
        if (make_path(child, sizeof(child), path, entry->d_name) < 0 ||
            remove_tree(child) < 0) {
            result = -1;
            break;
        }
    }
    if (closedir(directory) < 0) {
        result = -1;
    }
    if (result == 0 && rmdir(path) < 0) {
        result = -1;
    }
    return result;
}

static char *new_root(void)
{
    char template[] = "/tmp/fsp-merge-test.XXXXXX";
    char *created = mkdtemp(template);
    return created == NULL ? NULL : strdup(created);
}

static copy_conflict_action fixed_answer(
    const char *src,
    const char *dst,
    void *opaque)
{
    conflict_state *state = (conflict_state *)opaque;
    (void)src;
    (void)dst;
    state->calls++;
    return state->action;
}

static int find_matching_tmp_backup(
    const char *expected_content,
    char *found_path,
    size_t found_size)
{
    DIR *tmp_dir = opendir("/tmp");
    if (tmp_dir == NULL) {
        return 0;
    }
    int found = 0;
    for (;;) {
        struct dirent *entry = readdir(tmp_dir);
        if (entry == NULL) {
            break;
        }
        if (strncmp(entry->d_name, "fsp-overwrite-", 14) != 0) {
            continue;
        }
        char candidate[4096];
        if (make_path(candidate, sizeof(candidate), "/tmp", entry->d_name) < 0) {
            continue;
        }
        if (has_text(candidate, expected_content)) {
            if (found_path != NULL && found_size > 0) {
                snprintf(found_path, found_size, "%s", candidate);
            }
            found = 1;
            break;
        }
    }
    (void)closedir(tmp_dir);
    return found;
}

static int test_copy_directory_into_existing_container(void)
{
    char *root = new_root();
    char src[4096], dst[4096], target[4096], path[4096];
    int ok = 0;

    if (root == NULL ||
        make_path(src, sizeof(src), root, "wallpaper") < 0 ||
        make_path(dst, sizeof(dst), root, "wallpaper-cp") < 0 ||
        mkdir(src, 0700) < 0 || mkdir(dst, 0700) < 0 ||
        make_path(path, sizeof(path), src, "photo.jpg") < 0 ||
        write_text(path, "image bytes") < 0 ||
        make_path(path, sizeof(path), dst, "keep.txt") < 0 ||
        write_text(path, "keep existing destination content") < 0 ||
        make_path(target, sizeof(target), dst, "wallpaper") < 0) {
        goto done;
    }

    if (copy_path_interactive(src, dst, NULL, NULL) < 0 ||
        make_path(path, sizeof(path), target, "photo.jpg") < 0 ||
        !has_text(path, "image bytes")) {
        goto done;
    }

    if (make_path(path, sizeof(path), dst, "keep.txt") < 0 ||
        !has_text(path, "keep existing destination content")) {
        goto done;
    }

    ok = 1;

done:
    if (root != NULL) {
        (void)remove_tree(root);
        free(root);
    }
    return ok ? 0 : -1;
}

static int test_merge_existing_source_named_directory(void)
{
    char *root = new_root();
    char src[4096], dst[4096], target[4096];
    char path[4096], nested_src[4096], nested_dst[4096], alias[4096];
    conflict_state state = {COPY_CONFLICT_OVERWRITE, 0};
    struct stat before;
    struct stat after;
    int ok = 0;

    if (root == NULL ||
        make_path(src, sizeof(src), root, "source") < 0 ||
        make_path(dst, sizeof(dst), root, "destination") < 0 ||
        mkdir(src, 0700) < 0 || mkdir(dst, 0700) < 0 ||
        make_path(target, sizeof(target), dst, "source") < 0 ||
        mkdir(target, 0700) < 0 ||
        make_path(path, sizeof(path), src, "replace.txt") < 0 ||
        write_text(path, "new version") < 0 ||
        make_path(path, sizeof(path), src, "fresh.txt") < 0 ||
        write_text(path, "fresh file") < 0 ||
        make_path(nested_src, sizeof(nested_src), src, "nested") < 0 ||
        mkdir(nested_src, 0700) < 0 ||
        make_path(path, sizeof(path), nested_src, "nested-new.txt") < 0 ||
        write_text(path, "nested new") < 0 ||
        make_path(path, sizeof(path), target, "replace.txt") < 0 ||
        write_text(path, "old version") < 0 ||
        chmod(path, 0640) < 0 ||
        stat(path, &before) < 0 ||
        make_path(alias, sizeof(alias), target, "replace-hardlink.txt") < 0 ||
        link(path, alias) < 0 ||
        make_path(path, sizeof(path), target, "keep.txt") < 0 ||
        write_text(path, "keep me") < 0 ||
        make_path(nested_dst, sizeof(nested_dst), target, "nested") < 0 ||
        mkdir(nested_dst, 0700) < 0 ||
        make_path(path, sizeof(path), nested_dst, "keep-nested.txt") < 0 ||
        write_text(path, "keep nested") < 0) {
        goto done;
    }

    if (copy_path_interactive(src, dst, fixed_answer, &state) < 0 ||
        state.calls != 1) {
        goto done;
    }

    if (make_path(path, sizeof(path), target, "replace.txt") < 0 ||
        !has_text(path, "new version") ||
        stat(path, &after) < 0 ||
        before.st_dev != after.st_dev ||
        before.st_ino != after.st_ino ||
        (before.st_mode & 07777) != (after.st_mode & 07777)) {
        goto done;
    }

    if (!has_text(alias, "new version") ||
        make_path(path, sizeof(path), target, "fresh.txt") < 0 ||
        !has_text(path, "fresh file") ||
        make_path(path, sizeof(path), nested_dst, "nested-new.txt") < 0 ||
        !has_text(path, "nested new") ||
        make_path(path, sizeof(path), target, "keep.txt") < 0 ||
        !has_text(path, "keep me") ||
        make_path(path, sizeof(path), nested_dst, "keep-nested.txt") < 0 ||
        !has_text(path, "keep nested")) {
        goto done;
    }

    ok = 1;

done:
    if (root != NULL) {
        (void)remove_tree(root);
        free(root);
    }
    return ok ? 0 : -1;
}

static int test_skip_conflict(void)
{
    char *root = new_root();
    char src[4096], dst[4096], target[4096], path[4096];
    conflict_state state = {COPY_CONFLICT_SKIP, 0};
    int ok = 0;

    if (root == NULL ||
        make_path(src, sizeof(src), root, "source") < 0 ||
        make_path(dst, sizeof(dst), root, "destination") < 0 ||
        mkdir(src, 0700) < 0 || mkdir(dst, 0700) < 0 ||
        make_path(target, sizeof(target), dst, "source") < 0 ||
        mkdir(target, 0700) < 0 ||
        make_path(path, sizeof(path), src, "same.txt") < 0 ||
        write_text(path, "source version") < 0 ||
        make_path(path, sizeof(path), target, "same.txt") < 0 ||
        write_text(path, "destination version") < 0) {
        goto done;
    }

    if (copy_path_interactive(src, dst, fixed_answer, &state) < 0 ||
        state.calls != 1 ||
        !has_text(path, "destination version")) {
        goto done;
    }

    ok = 1;

done:
    if (root != NULL) {
        (void)remove_tree(root);
        free(root);
    }
    return ok ? 0 : -1;
}

static int test_cancel_conflict(void)
{
    char *root = new_root();
    char src[4096], dst[4096], target[4096], path[4096];
    conflict_state state = {COPY_CONFLICT_CANCEL, 0};
    int ok = 0;

    if (root == NULL ||
        make_path(src, sizeof(src), root, "source") < 0 ||
        make_path(dst, sizeof(dst), root, "destination") < 0 ||
        mkdir(src, 0700) < 0 || mkdir(dst, 0700) < 0 ||
        make_path(target, sizeof(target), dst, "source") < 0 ||
        mkdir(target, 0700) < 0 ||
        make_path(path, sizeof(path), src, "same.txt") < 0 ||
        write_text(path, "source version") < 0 ||
        make_path(path, sizeof(path), target, "same.txt") < 0 ||
        write_text(path, "destination version") < 0) {
        goto done;
    }

    errno = 0;
    if (copy_path_interactive(src, dst, fixed_answer, &state) != -1 ||
        errno != ECANCELED || state.calls != 1 ||
        !has_text(path, "destination version")) {
        goto done;
    }

    ok = 1;

done:
    if (root != NULL) {
        (void)remove_tree(root);
        free(root);
    }
    return ok ? 0 : -1;
}

static int test_file_into_existing_directory(void)
{
    char *root = new_root();
    char src[4096], dst[4096], path[4096];
    conflict_state state = {COPY_CONFLICT_OVERWRITE, 0};
    struct stat before;
    struct stat after;
    int ok = 0;

    if (root == NULL ||
        make_path(src, sizeof(src), root, "photo.jpg") < 0 ||
        make_path(dst, sizeof(dst), root, "photos") < 0 ||
        mkdir(dst, 0700) < 0 ||
        write_text(src, "new photo bytes") < 0 ||
        make_path(path, sizeof(path), dst, "photo.jpg") < 0 ||
        write_text(path, "old photo bytes") < 0 ||
        chmod(path, 0600) < 0 ||
        stat(path, &before) < 0) {
        goto done;
    }

    if (copy_path_interactive(src, dst, fixed_answer, &state) < 0 ||
        state.calls != 1 ||
        !has_text(path, "new photo bytes") ||
        stat(path, &after) < 0 ||
        before.st_dev != after.st_dev ||
        before.st_ino != after.st_ino ||
        (before.st_mode & 0777) != (after.st_mode & 0777)) {
        goto done;
    }

    ok = 1;

done:
    if (root != NULL) {
        (void)remove_tree(root);
        free(root);
    }
    return ok ? 0 : -1;
}

static int test_trailing_slash_source(void)
{
    char *root = new_root();
    char src[4096], src_slash[4096], dst[4096], target[4096], path[4096];
    int ok = 0;

    if (root == NULL ||
        make_path(src, sizeof(src), root, "photos") < 0 ||
        make_path(dst, sizeof(dst), root, "container") < 0 ||
        mkdir(src, 0700) < 0 || mkdir(dst, 0700) < 0 ||
        make_path(path, sizeof(path), src, "one.jpg") < 0 ||
        write_text(path, "photo") < 0 ||
        snprintf(src_slash, sizeof(src_slash), "%s/", src) >=
            (int)sizeof(src_slash) ||
        make_path(target, sizeof(target), dst, "photos") < 0) {
        goto done;
    }

    if (copy_path_interactive(src_slash, dst, NULL, NULL) < 0 ||
        make_path(path, sizeof(path), target, "one.jpg") < 0 ||
        !has_text(path, "photo")) {
        goto done;
    }

    ok = 1;

done:
    if (root != NULL) {
        (void)remove_tree(root);
        free(root);
    }
    return ok ? 0 : -1;
}

static int test_destination_inside_source_rejected(void)
{
    char *root = new_root();
    char src[4096], dst[4096];
    int ok = 0;

    if (root == NULL ||
        make_path(src, sizeof(src), root, "source") < 0 ||
        mkdir(src, 0700) < 0 ||
        make_path(dst, sizeof(dst), src, "inside") < 0 ||
        mkdir(dst, 0700) < 0) {
        goto done;
    }

    errno = 0;
    if (copy_path_interactive(src, dst, fixed_answer, NULL) != -1 ||
        errno != EINVAL) {
        goto done;
    }

    ok = 1;

done:
    if (root != NULL) {
        (void)remove_tree(root);
        free(root);
    }
    return ok ? 0 : -1;
}

static int link_target_equals(const char *path, const char *expected)
{
    char buffer[4096];
    ssize_t length = readlink(path, buffer, sizeof(buffer) - 1);
    if (length < 0) {
        return 0;
    }
    buffer[length] = '\0';
    return strcmp(buffer, expected) == 0;
}

static int test_symbolic_link_source_is_preserved(void)
{
    char *root = new_root();
    char target[4096], source_link[4096], destination_link[4096];
    struct timespec wanted[2] = {
        {1600000500, 345678912},
        {1600000600, 765432198}
    };
    struct stat source_info, destination_info;
    int ok = 0;

    if (root == NULL ||
        make_path(target, sizeof(target), root, "target.txt") < 0 ||
        make_path(source_link, sizeof(source_link), root, "source-link") < 0 ||
        make_path(destination_link, sizeof(destination_link), root, "copied-link") < 0 ||
        write_text(target, "symbolic link target data") < 0 ||
        symlink("target.txt", source_link) < 0 ||
        utimensat(AT_FDCWD, source_link, wanted, AT_SYMLINK_NOFOLLOW) < 0 ||
        lstat(source_link, &source_info) < 0) {
        goto done;
    }

    if (copy_path_interactive(source_link, destination_link, NULL, NULL) < 0 ||
        lstat(destination_link, &destination_info) < 0 ||
        !S_ISLNK(destination_info.st_mode) ||
        !link_target_equals(destination_link, "target.txt") ||
        !has_text(destination_link, "symbolic link target data") ||
        source_info.st_atim.tv_sec != destination_info.st_atim.tv_sec ||
        source_info.st_atim.tv_nsec != destination_info.st_atim.tv_nsec ||
        source_info.st_mtim.tv_sec != destination_info.st_mtim.tv_sec ||
        source_info.st_mtim.tv_nsec != destination_info.st_mtim.tv_nsec) {
        goto done;
    }

    ok = 1;

done:
    if (root != NULL) {
        (void)remove_tree(root);
        free(root);
    }
    return ok ? 0 : -1;
}

static int test_dangling_symbolic_link_is_preserved(void)
{
    char *root = new_root();
    char source_link[4096], destination_link[4096];
    struct stat link_info;
    int ok = 0;

    if (root == NULL ||
        make_path(source_link, sizeof(source_link), root, "dangling") < 0 ||
        make_path(destination_link, sizeof(destination_link), root, "dangling-copy") < 0 ||
        symlink("missing-target", source_link) < 0 ||
        copy_path_interactive(source_link, destination_link, NULL, NULL) < 0 ||
        lstat(destination_link, &link_info) < 0 ||
        !S_ISLNK(link_info.st_mode) ||
        !link_target_equals(destination_link, "missing-target")) {
        goto done;
    }

    errno = 0;
    if (access(destination_link, F_OK) == 0 || errno != ENOENT) {
        goto done;
    }

    ok = 1;

done:
    if (root != NULL) {
        (void)remove_tree(root);
        free(root);
    }
    return ok ? 0 : -1;
}

static int test_nested_symbolic_link_is_preserved(void)
{
    char *root = new_root();
    char source_dir[4096], destination_dir[4096], source_target[4096];
    char source_link[4096], copied_root[4096], copied_link[4096];
    struct stat link_info;
    int ok = 0;

    if (root == NULL ||
        make_path(source_dir, sizeof(source_dir), root, "source-tree") < 0 ||
        make_path(destination_dir, sizeof(destination_dir), root, "destination") < 0 ||
        mkdir(source_dir, 0700) < 0 ||
        mkdir(destination_dir, 0700) < 0 ||
        make_path(source_target, sizeof(source_target), source_dir, "target.txt") < 0 ||
        make_path(source_link, sizeof(source_link), source_dir, "shortcut") < 0 ||
        write_text(source_target, "nested target") < 0 ||
        symlink("target.txt", source_link) < 0 ||
        make_path(copied_root, sizeof(copied_root), destination_dir, "source-tree") < 0 ||
        make_path(copied_link, sizeof(copied_link), copied_root, "shortcut") < 0 ||
        copy_path_interactive(source_dir, destination_dir, NULL, NULL) < 0 ||
        lstat(copied_link, &link_info) < 0 ||
        !S_ISLNK(link_info.st_mode) ||
        !link_target_equals(copied_link, "target.txt") ||
        !has_text(copied_link, "nested target")) {
        goto done;
    }

    ok = 1;

done:
    if (root != NULL) {
        (void)remove_tree(root);
        free(root);
    }
    return ok ? 0 : -1;
}

static int test_symbolic_link_conflict_can_be_overwritten(void)
{
    char *root = new_root();
    char source_link[4096], destination_link[4096];
    conflict_state state = {COPY_CONFLICT_OVERWRITE, 0};
    struct stat link_info;
    int ok = 0;

    if (root == NULL ||
        make_path(source_link, sizeof(source_link), root, "source-link") < 0 ||
        make_path(destination_link, sizeof(destination_link), root, "destination-link") < 0 ||
        symlink("new-target", source_link) < 0 ||
        symlink("old-target", destination_link) < 0 ||
        copy_path_interactive(source_link, destination_link, fixed_answer, &state) < 0 ||
        state.calls != 1 ||
        lstat(destination_link, &link_info) < 0 ||
        !S_ISLNK(link_info.st_mode) ||
        !link_target_equals(destination_link, "new-target")) {
        goto done;
    }

    ok = 1;

done:
    if (root != NULL) {
        (void)remove_tree(root);
        free(root);
    }
    return ok ? 0 : -1;
}

static int test_new_symlink_is_added_to_existing_merge_tree(void)
{
    char *root = new_root();
    char source_dir[4096], destination_dir[4096], merge_dir[4096];
    char source_target[4096], source_link[4096], merged_link[4096];
    struct stat link_info;
    int ok = 0;

    if (root == NULL ||
        make_path(source_dir, sizeof(source_dir), root, "source-tree") < 0 ||
        make_path(destination_dir, sizeof(destination_dir), root, "container") < 0 ||
        mkdir(source_dir, 0700) < 0 ||
        mkdir(destination_dir, 0700) < 0 ||
        make_path(merge_dir, sizeof(merge_dir), destination_dir, "source-tree") < 0 ||
        mkdir(merge_dir, 0700) < 0 ||
        make_path(source_target, sizeof(source_target), source_dir, "target.txt") < 0 ||
        make_path(source_link, sizeof(source_link), source_dir, "shortcut") < 0 ||
        make_path(merged_link, sizeof(merged_link), merge_dir, "shortcut") < 0 ||
        write_text(source_target, "merge link target") < 0 ||
        symlink("target.txt", source_link) < 0 ||
        copy_path_interactive(source_dir, destination_dir, NULL, NULL) < 0 ||
        lstat(merged_link, &link_info) < 0 ||
        !S_ISLNK(link_info.st_mode) ||
        !link_target_equals(merged_link, "target.txt") ||
        !has_text(merged_link, "merge link target")) {
        goto done;
    }

    ok = 1;

done:
    if (root != NULL) {
        (void)remove_tree(root);
        free(root);
    }
    return ok ? 0 : -1;
}

static int test_directory_timestamps_are_preserved(void)
{
    char *root = new_root();
    char source_dir[4096], destination_dir[4096], copied_dir[4096];
    char file_path[4096];
    struct timespec wanted[2] = {
        {1600000100, 123456789},
        {1600000200, 987654321}
    };
    struct stat source_info, destination_info;
    int ok = 0;

    if (root == NULL ||
        make_path(source_dir, sizeof(source_dir), root, "timestamp-source") < 0 ||
        make_path(destination_dir, sizeof(destination_dir), root, "container") < 0 ||
        mkdir(source_dir, 0700) < 0 ||
        mkdir(destination_dir, 0700) < 0 ||
        make_path(file_path, sizeof(file_path), source_dir, "data.txt") < 0 ||
        write_text(file_path, "timestamp data") < 0 ||
        utimensat(AT_FDCWD, source_dir, wanted, 0) < 0 ||
        stat(source_dir, &source_info) < 0 ||
        make_path(copied_dir, sizeof(copied_dir), destination_dir, "timestamp-source") < 0 ||
        copy_path_interactive(source_dir, destination_dir, NULL, NULL) < 0 ||
        stat(copied_dir, &destination_info) < 0) {
        goto done;
    }

    if (source_info.st_mtim.tv_sec != destination_info.st_mtim.tv_sec ||
        source_info.st_mtim.tv_nsec != destination_info.st_mtim.tv_nsec ||
        source_info.st_atim.tv_sec != destination_info.st_atim.tv_sec ||
        source_info.st_atim.tv_nsec != destination_info.st_atim.tv_nsec) {
        goto done;
    }

    ok = 1;

done:
    if (root != NULL) {
        (void)remove_tree(root);
        free(root);
    }
    return ok ? 0 : -1;
}

static int test_directory_file_type_conflict(void)
{
    char *root = new_root();
    char src[4096], dst[4096], target[4096], path[4096];
    int ok = 0;

    if (root == NULL ||
        make_path(src, sizeof(src), root, "source") < 0 ||
        make_path(dst, sizeof(dst), root, "destination") < 0 ||
        mkdir(src, 0700) < 0 || mkdir(dst, 0700) < 0 ||
        make_path(target, sizeof(target), dst, "source") < 0 ||
        mkdir(target, 0700) < 0 ||
        make_path(path, sizeof(path), src, "node") < 0 ||
        mkdir(path, 0700) < 0 ||
        make_path(path, sizeof(path), target, "node") < 0 ||
        write_text(path, "a file where a directory is expected") < 0) {
        goto done;
    }

    errno = 0;
    if (copy_path_interactive(src, dst, fixed_answer, NULL) != -1 ||
        errno != ENOTDIR) {
        goto done;
    }

    ok = 1;

done:
    if (root != NULL) {
        (void)remove_tree(root);
        free(root);
    }
    return ok ? 0 : -1;
}

#ifdef COPY_TEST_WRAP_SYSCALLS
static int run_overwrite_restore_case(
    merge_fault_mode_t fault_mode,
    const char *original_marker)
{
    char *root = new_root();
    char src[4096], dst[4096];
    conflict_state state = {COPY_CONFLICT_OVERWRITE, 0};
    struct stat before;
    struct stat after;
    int ok = 0;

    reset_fault_state();

    if (root == NULL ||
        make_path(src, sizeof(src), root, "src.txt") < 0 ||
        make_path(dst, sizeof(dst), root, "dst.txt") < 0 ||
        write_text(src, "replacement payload that fails mid-copy") < 0 ||
        write_text(dst, original_marker) < 0 ||
        stat(dst, &before) < 0) {
        goto done;
    }

    g_fault_mode = fault_mode;
    errno = 0;
    if (copy_path_interactive(src, dst, fixed_answer, &state) != -1 ||
        errno != EIO ||
        !g_destination_truncated ||
        state.calls != 1) {
        goto done;
    }

    if (!has_text(dst, original_marker) ||
        stat(dst, &after) < 0 ||
        before.st_dev != after.st_dev ||
        before.st_ino != after.st_ino ||
        find_matching_tmp_backup(original_marker, NULL, 0)) {
        goto done;
    }

    ok = 1;

done:
    reset_fault_state();
    if (root != NULL) {
        (void)remove_tree(root);
        free(root);
    }
    return ok ? 0 : -1;
}

static int test_overwrite_restores_on_read_failure(void)
{
    return run_overwrite_restore_case(
        MERGE_FAULT_READ_AFTER_TRUNCATE,
        "original-bytes-read-failure-case");
}

static int test_overwrite_restores_on_write_failure(void)
{
    return run_overwrite_restore_case(
        MERGE_FAULT_WRITE_AFTER_TRUNCATE,
        "original-bytes-write-failure-case");
}

static int test_overwrite_restores_on_fsync_failure(void)
{
    return run_overwrite_restore_case(
        MERGE_FAULT_FSYNC_AFTER_TRUNCATE,
        "original-bytes-fsync-failure-case");
}

static int test_overwrite_retains_backup_when_restore_fails(void)
{
    char *root = new_root();
    char src[4096], dst[4096], backup_path[4096];
    const char *original_marker = "original-bytes-retained-in-tmp-backup";
    conflict_state state = {COPY_CONFLICT_OVERWRITE, 0};
    int ok = 0;

    backup_path[0] = '\0';
    reset_fault_state();

    if (root == NULL ||
        make_path(src, sizeof(src), root, "src.txt") < 0 ||
        make_path(dst, sizeof(dst), root, "dst.txt") < 0 ||
        write_text(src, "new content that cannot be written") < 0 ||
        write_text(dst, original_marker) < 0) {
        goto done;
    }

    g_fault_mode = MERGE_FAULT_RESTORE_WRITE;
    errno = 0;
    if (copy_path_interactive(src, dst, fixed_answer, &state) != -1 ||
        errno != ENOSPC ||
        !g_destination_truncated ||
        state.calls != 1) {
        goto done;
    }

    if (!find_matching_tmp_backup(
            original_marker,
            backup_path,
            sizeof(backup_path))) {
        goto done;
    }

    ok = 1;

done:
    reset_fault_state();
    if (backup_path[0] != '\0') {
        (void)unlink(backup_path);
    }
    if (root != NULL) {
        (void)remove_tree(root);
        free(root);
    }
    return ok ? 0 : -1;
}
#endif

int main(void)
{
    struct {
        const char *name;
        int (*run)(void);
    } tests[] = {
        {"copy directory into existing container under source basename",
         test_copy_directory_into_existing_container},
        {"merge existing source-named directory and overwrite in place",
         test_merge_existing_source_named_directory},
        {"skip a conflicting file", test_skip_conflict},
        {"cancel on a conflicting file", test_cancel_conflict},
        {"copy a file into an existing directory and preserve destination inode",
         test_file_into_existing_directory},
        {"accept a directory source with a trailing slash",
         test_trailing_slash_source},
        {"reject destination inside source", test_destination_inside_source_rejected},
        {"preserve a top-level symbolic link without following it",
         test_symbolic_link_source_is_preserved},
        {"preserve dangling symbolic links", test_dangling_symbolic_link_is_preserved},
        {"preserve symbolic links inside copied directories",
         test_nested_symbolic_link_is_preserved},
        {"add new symbolic links when merging into an existing directory",
         test_new_symlink_is_added_to_existing_merge_tree},
        {"overwrite an existing symbolic link after confirmation",
         test_symbolic_link_conflict_can_be_overwritten},
        {"preserve source directory timestamps", test_directory_timestamps_are_preserved},
        {"reject file/directory type conflicts", test_directory_file_type_conflict}
#ifdef COPY_TEST_WRAP_SYSCALLS
        ,
        {"restore destination bytes when read fails after truncation",
         test_overwrite_restores_on_read_failure},
        {"restore destination bytes when write fails after truncation",
         test_overwrite_restores_on_write_failure},
        {"restore destination bytes when fsync fails after truncation",
         test_overwrite_restores_on_fsync_failure},
        {"retain /tmp backup when restore itself fails",
         test_overwrite_retains_backup_when_restore_fails}
#endif
    };

    size_t count = sizeof(tests) / sizeof(tests[0]);
    for (size_t i = 0; i < count; i++) {
        if (tests[i].run() < 0) {
            fprintf(stderr, "[FAIL] %s\n", tests[i].name);
            return EXIT_FAILURE;
        }
        printf("[PASS] %s\n", tests[i].name);
    }
#ifndef COPY_TEST_WRAP_SYSCALLS
    printf("[SKIP] overwrite backup/restore fault-injection tests "
           "(GNU-compatible linker --wrap unavailable)\n");
#endif
    printf("%zu tests passed.\n", count);
    return EXIT_SUCCESS;
}
