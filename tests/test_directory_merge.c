#define _POSIX_C_SOURCE 200809L
#define _XOPEN_SOURCE 700

#include "copy.h"

#include <dirent.h>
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
    void *opaque
)
{
    conflict_state *state = (conflict_state *)opaque;
    (void)src;
    (void)dst;
    state->calls++;
    return state->action;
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

static int test_symbolic_link_source_rejected(void)
{
    char *root = new_root();
    char real_file[4096], link_file[4096], dst[4096];
    int ok = 0;

    if (root == NULL ||
        make_path(real_file, sizeof(real_file), root, "real.txt") < 0 ||
        make_path(link_file, sizeof(link_file), root, "link.txt") < 0 ||
        make_path(dst, sizeof(dst), root, "copy.txt") < 0 ||
        write_text(real_file, "data") < 0 ||
        symlink(real_file, link_file) < 0) {
        goto done;
    }

    errno = 0;
    if (copy_path_interactive(link_file, dst, fixed_answer, NULL) != -1 ||
        errno != ENOTSUP) {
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
        {"reject symbolic-link source", test_symbolic_link_source_rejected},
        {"reject file/directory type conflicts", test_directory_file_type_conflict}
    };

    size_t count = sizeof(tests) / sizeof(tests[0]);

    for (size_t i = 0; i < count; i++) {
        if (tests[i].run() < 0) {
            fprintf(stderr, "[FAIL] %s\n", tests[i].name);
            return EXIT_FAILURE;
        }
        printf("[PASS] %s\n", tests[i].name);
    }

    printf("%zu tests passed.\n", count);
    return EXIT_SUCCESS;
}
