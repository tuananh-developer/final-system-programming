#define _POSIX_C_SOURCE 200809L
#define _XOPEN_SOURCE 700

#include "copy.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#ifndef PATH_MAX
#define PATH_MAX 4096
#endif

typedef enum {
    FAULT_NONE = 0,
    FAULT_WRITE_AFTER_SHORT_WRITE,
    FAULT_READ,
    FAULT_CLOSE_DESTINATION,
    FAULT_CLOSE_SOURCE,
    FAULT_READ_EINTR_ONCE,
    FAULT_WRITE_EINTR_ONCE,
    FAULT_RACED_SYMLINK,
    FAULT_RACED_FIFO
} fault_mode_t;

static fault_mode_t g_fault_mode = FAULT_NONE;
static int g_write_calls;
static int g_close_calls;
static int g_read_calls;
static int g_lstat_injected;
static const char *g_raced_source_path;
static char g_temp_dir[PATH_MAX];
static unsigned int g_passed;
static unsigned int g_failed;

#ifdef COPY_TEST_WRAP_SYSCALLS
ssize_t __real_read(int fd, void *buf, size_t count);
ssize_t __real_write(int fd, const void *buf, size_t count);
int __real_close(int fd);
int __real_lstat(const char *path, struct stat *st);

ssize_t __wrap_read(int fd, void *buf, size_t count)
{
    if (g_fault_mode == FAULT_READ) {
        errno = EIO;
        return -1;
    }
    if (g_fault_mode == FAULT_READ_EINTR_ONCE && ++g_read_calls == 1) {
        errno = EINTR;
        return -1;
    }
    return __real_read(fd, buf, count);
}

int __wrap_lstat(const char *path, struct stat *st)
{
    int rc = __real_lstat(path, st);
    if (rc == 0 && !g_lstat_injected && g_raced_source_path != NULL &&
        strcmp(path, g_raced_source_path) == 0 &&
        (g_fault_mode == FAULT_RACED_SYMLINK ||
         g_fault_mode == FAULT_RACED_FIFO)) {
        /* Simulate the path changing after the initial type check. */
        st->st_mode = (st->st_mode & ~S_IFMT) | S_IFREG;
        g_lstat_injected = 1;
    }
    return rc;
}

ssize_t __wrap_write(int fd, const void *buf, size_t count)
{
    if (g_fault_mode == FAULT_WRITE_EINTR_ONCE && ++g_write_calls == 1) {
        errno = EINTR;
        return -1;
    }
    if (g_fault_mode == FAULT_WRITE_AFTER_SHORT_WRITE) {
        ++g_write_calls;
        if (g_write_calls == 1) {
            size_t short_count = count > 13 ? 13 : count;
            return __real_write(fd, buf, short_count);
        }
        if (g_write_calls == 2) {
            errno = EIO;
            return -1;
        }
    }
    return __real_write(fd, buf, count);
}

int __wrap_close(int fd)
{
    if (g_fault_mode == FAULT_CLOSE_DESTINATION ||
        g_fault_mode == FAULT_CLOSE_SOURCE) {
        ++g_close_calls;
        int target_call = g_fault_mode == FAULT_CLOSE_DESTINATION ? 1 : 2;
        if (g_close_calls == target_call) {
            int rc = __real_close(fd);
            if (rc != 0) {
                return rc;
            }
            errno = EIO;
            return -1;
        }
    }
    return __real_close(fd);
}
#endif

static void make_path(char *out, size_t out_size, const char *name)
{
    int n = snprintf(out, out_size, "%s/%s", g_temp_dir, name);
    if (n < 0 || (size_t)n >= out_size) {
        fprintf(stderr, "test setup: path is too long\n");
        exit(EXIT_FAILURE);
    }
}

static int write_all(int fd, const unsigned char *data, size_t size)
{
    size_t offset = 0;
    while (offset < size) {
        ssize_t written = write(fd, data + offset, size - offset);
        if (written < 0) {
            if (errno == EINTR) {
                continue;
            }
            return -1;
        }
        if (written == 0) {
            errno = EIO;
            return -1;
        }
        offset += (size_t)written;
    }
    return 0;
}

static int write_file(const char *path, const unsigned char *data, size_t size)
{
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (fd < 0) {
        return -1;
    }

    int rc = write_all(fd, data, size);
    int saved_errno = errno;
    if (close(fd) != 0 && rc == 0) {
        saved_errno = errno;
        rc = -1;
    }
    if (rc != 0) {
        errno = saved_errno;
    }
    return rc;
}

static int files_equal(const char *left, const char *right)
{
    unsigned char a[4096];
    unsigned char b[4096];
    int left_fd = open(left, O_RDONLY);
    if (left_fd < 0) {
        return -1;
    }
    int right_fd = open(right, O_RDONLY);
    if (right_fd < 0) {
        int saved_errno = errno;
        (void)close(left_fd);
        errno = saved_errno;
        return -1;
    }

    int equal = 1;
    for (;;) {
        ssize_t na;
        do {
            na = read(left_fd, a, sizeof(a));
        } while (na < 0 && errno == EINTR);
        if (na < 0) {
            equal = -1;
            break;
        }

        ssize_t nb;
        do {
            nb = read(right_fd, b, sizeof(b));
        } while (nb < 0 && errno == EINTR);
        if (nb < 0) {
            equal = -1;
            break;
        }

        if (na != nb || (na > 0 && memcmp(a, b, (size_t)na) != 0)) {
            equal = 0;
            break;
        }
        if (na == 0) {
            break;
        }
    }

    int saved_errno = errno;
    if (close(left_fd) != 0 && equal == 1) {
        saved_errno = errno;
        equal = -1;
    }
    if (close(right_fd) != 0 && equal == 1) {
        saved_errno = errno;
        equal = -1;
    }
    if (equal < 0) {
        errno = saved_errno;
    }
    return equal;
}

static int path_exists(const char *path)
{
    struct stat st;
    if (lstat(path, &st) == 0) {
        return 1;
    }
    if (errno == ENOENT) {
        return 0;
    }
    return -1;
}

static void remove_test_tree(const char *path)
{
    struct stat st;
    if (lstat(path, &st) != 0) {
        return;
    }
    if (!S_ISDIR(st.st_mode)) {
        (void)unlink(path);
        return;
    }

    DIR *dir = opendir(path);
    if (dir == NULL) {
        return;
    }
    for (;;) {
        errno = 0;
        struct dirent *entry = readdir(dir);
        if (entry == NULL) {
            break;
        }
        if (strcmp(entry->d_name, ".") == 0 ||
            strcmp(entry->d_name, "..") == 0) {
            continue;
        }
        char child[PATH_MAX];
        int n = snprintf(child, sizeof(child), "%s/%s", path, entry->d_name);
        if (n > 0 && (size_t)n < sizeof(child)) {
            remove_test_tree(child);
        }
    }
    (void)closedir(dir);
    (void)rmdir(path);
}

static int test_null_arguments(void)
{
    errno = 0;
    if (copy_file(NULL, "unused") != -1 || errno != EINVAL) {
        return 0;
    }
    errno = 0;
    return copy_file("unused", NULL) == -1 && errno == EINVAL;
}

static int test_missing_source(void)
{
    char dst[PATH_MAX], src[PATH_MAX];
    make_path(src, sizeof(src), "missing-source");
    make_path(dst, sizeof(dst), "missing-destination");
    errno = 0;
    int rc = copy_file(src, dst);
    int saved_errno = errno;
    return rc == -1 && saved_errno == ENOENT && path_exists(dst) == 0;
}

static int test_text_file(void)
{
    char src[PATH_MAX], dst[PATH_MAX];
    static const unsigned char text[] =
        "POSIX file copy regression test\nsecond line\n";
    make_path(src, sizeof(src), "text-source");
    make_path(dst, sizeof(dst), "text-destination");
    return write_file(src, text, sizeof(text) - 1) == 0 &&
           copy_file(src, dst) == 0 && files_equal(src, dst) == 1;
}

static int test_binary_file(void)
{
    char src[PATH_MAX], dst[PATH_MAX];
    static const unsigned char binary[] = {
        0x00, 0x01, 0x7f, 0x80, 0xff, 'P', 'O', 'S', 'I', 'X', 0x00, 0xfe
    };
    make_path(src, sizeof(src), "binary-source");
    make_path(dst, sizeof(dst), "binary-destination");
    return write_file(src, binary, sizeof(binary)) == 0 &&
           copy_file(src, dst) == 0 && files_equal(src, dst) == 1;
}

static int test_empty_file(void)
{
    char src[PATH_MAX], dst[PATH_MAX];
    struct stat st;
    make_path(src, sizeof(src), "empty-source");
    make_path(dst, sizeof(dst), "empty-destination");
    return write_file(src, NULL, 0) == 0 &&
           copy_file(src, dst) == 0 &&
           stat(dst, &st) == 0 && st.st_size == 0;
}

static int test_source_timestamps_are_preserved(void)
{
    char src[PATH_MAX], dst[PATH_MAX];
    struct timespec wanted[2] = {
        {1600000300, 234567891},
        {1600000400, 876543219}
    };
    struct stat source_info, destination_info;

    make_path(src, sizeof(src), "timestamp-source");
    make_path(dst, sizeof(dst), "timestamp-destination");

    if (write_file(src, (const unsigned char *)"timestamps", 10) != 0 ||
        utimensat(AT_FDCWD, src, wanted, 0) != 0 ||
        stat(src, &source_info) != 0 ||
        copy_file(src, dst) != 0 ||
        stat(dst, &destination_info) != 0) {
        return 0;
    }

    return source_info.st_atim.tv_sec == destination_info.st_atim.tv_sec &&
           source_info.st_atim.tv_nsec == destination_info.st_atim.tv_nsec &&
           source_info.st_mtim.tv_sec == destination_info.st_mtim.tv_sec &&
           source_info.st_mtim.tv_nsec == destination_info.st_mtim.tv_nsec;
}

static int test_large_file_and_independent_inode(void)
{
    char src[PATH_MAX], dst[PATH_MAX];
    const size_t size = 256U * 1024U + 37U;
    unsigned char *data = malloc(size);
    if (data == NULL) {
        return 0;
    }
    for (size_t i = 0; i < size; ++i) {
        data[i] = (unsigned char)((i * 37U + i / 11U) & 0xffU);
    }

    make_path(src, sizeof(src), "large-source");
    make_path(dst, sizeof(dst), "large-destination");
    int ok = write_file(src, data, size) == 0 &&
             copy_file(src, dst) == 0 && files_equal(src, dst) == 1;
    free(data);
    if (!ok) {
        return 0;
    }

    struct stat source_st, destination_st;
    if (stat(src, &source_st) != 0 || stat(dst, &destination_st) != 0) {
        return 0;
    }
    return source_st.st_dev == destination_st.st_dev &&
           source_st.st_ino != destination_st.st_ino;
}

static int test_existing_destination_is_unchanged(void)
{
    char src[PATH_MAX], dst[PATH_MAX];
    static const unsigned char source[] = "new contents";
    static const unsigned char original[] = "keep existing contents";
    make_path(src, sizeof(src), "existing-source");
    make_path(dst, sizeof(dst), "existing-destination");
    if (write_file(src, source, sizeof(source) - 1) != 0 ||
        write_file(dst, original, sizeof(original) - 1) != 0) {
        return 0;
    }

    errno = 0;
    int rc = copy_file(src, dst);
    int saved_errno = errno;
    return rc == -1 && saved_errno == EEXIST &&
           files_equal(dst, src) == 0;
}

static int test_symlink_rejected(void)
{
    char src[PATH_MAX], link_path[PATH_MAX], dst[PATH_MAX];
    static const unsigned char data[] = "symlink target";
    make_path(src, sizeof(src), "symlink-target");
    make_path(link_path, sizeof(link_path), "symlink-source");
    make_path(dst, sizeof(dst), "symlink-destination");
    if (write_file(src, data, sizeof(data) - 1) != 0 ||
        symlink(src, link_path) != 0) {
        return 0;
    }

    errno = 0;
    int rc = copy_file(link_path, dst);
    int saved_errno = errno;
    return rc == -1 && saved_errno == ENOTSUP && path_exists(dst) == 0;
}

static int test_fifo_rejected_without_blocking(void)
{
    char fifo_path[PATH_MAX], dst[PATH_MAX];
    make_path(fifo_path, sizeof(fifo_path), "source-fifo");
    make_path(dst, sizeof(dst), "fifo-destination");
    if (mkfifo(fifo_path, 0600) != 0) {
        return 0;
    }

    errno = 0;
    int rc = copy_file(fifo_path, dst);
    int saved_errno = errno;
    return rc == -1 && saved_errno == ENOTSUP && path_exists(dst) == 0;
}

static int test_non_regular_directory_rejected(void)
{
    char dst[PATH_MAX];
    make_path(dst, sizeof(dst), "directory-as-file-destination");
    errno = 0;
    int rc = copy_file(g_temp_dir, dst);
    int saved_errno = errno;
    return rc == -1 && saved_errno == ENOTSUP && path_exists(dst) == 0;
}

static int test_umask_filters_destination_mode(void)
{
    char src[PATH_MAX], dst[PATH_MAX];
    static const unsigned char data[] = "permission test";
    struct stat st;
    make_path(src, sizeof(src), "mode-source");
    make_path(dst, sizeof(dst), "mode-destination");
    if (write_file(src, data, sizeof(data) - 1) != 0 || chmod(src, 0666) != 0) {
        return 0;
    }

    mode_t old_mask = umask(0077);
    int rc = copy_file(src, dst);
    int saved_errno = errno;
    (void)umask(old_mask);
    if (rc != 0 || stat(dst, &st) != 0) {
        errno = saved_errno;
        return 0;
    }
    return (st.st_mode & 0777) == 0600;
}

#ifdef COPY_TEST_WRAP_SYSCALLS
static int run_with_fault(const char *src, const char *dst, fault_mode_t mode,
                          int expected_errno)
{
    g_fault_mode = mode;
    g_write_calls = 0;
    g_close_calls = 0;
    g_read_calls = 0;
    g_lstat_injected = 0;
    g_raced_source_path = src;
    errno = 0;
    int rc = copy_file(src, dst);
    int saved_errno = errno;
    g_fault_mode = FAULT_NONE;
    g_raced_source_path = NULL;
    return rc == -1 && saved_errno == expected_errno;
}

static int test_read_failure_removes_destination(void)
{
    char src[PATH_MAX], dst[PATH_MAX];
    unsigned char data[128];
    memset(data, 0x5a, sizeof(data));
    make_path(src, sizeof(src), "read-failure-source");
    make_path(dst, sizeof(dst), "read-failure-destination");
    if (write_file(src, data, sizeof(data)) != 0 ||
        !run_with_fault(src, dst, FAULT_READ, EIO)) {
        return 0;
    }
    return path_exists(dst) == 0;
}

static int test_short_write_then_failure_removes_destination(void)
{
    char src[PATH_MAX], dst[PATH_MAX];
    unsigned char data[128U * 1024U];
    memset(data, 0xa5, sizeof(data));
    make_path(src, sizeof(src), "write-failure-source");
    make_path(dst, sizeof(dst), "write-failure-destination");
    if (write_file(src, data, sizeof(data)) != 0 ||
        !run_with_fault(src, dst, FAULT_WRITE_AFTER_SHORT_WRITE, EIO)) {
        return 0;
    }
    return path_exists(dst) == 0 && g_write_calls == 2;
}

static int test_destination_close_failure_removes_destination(void)
{
    char src[PATH_MAX], dst[PATH_MAX];
    static const unsigned char data[] = "close destination failure";
    make_path(src, sizeof(src), "close-destination-source");
    make_path(dst, sizeof(dst), "close-destination-target");
    if (write_file(src, data, sizeof(data) - 1) != 0 ||
        !run_with_fault(src, dst, FAULT_CLOSE_DESTINATION, EIO)) {
        return 0;
    }
    return path_exists(dst) == 0 && g_close_calls == 2;
}

static int test_source_close_failure_reports_error_but_keeps_complete_copy(void)
{
    char src[PATH_MAX], dst[PATH_MAX];
    static const unsigned char data[] = "source close failure after full copy";
    make_path(src, sizeof(src), "close-source-source");
    make_path(dst, sizeof(dst), "close-source-destination");
    if (write_file(src, data, sizeof(data) - 1) != 0 ||
        !run_with_fault(src, dst, FAULT_CLOSE_SOURCE, EIO)) {
        return 0;
    }
    /* The source close occurs after all bytes are copied and dst is closed. */
    return path_exists(dst) == 1 && files_equal(src, dst) == 1 &&
           g_close_calls == 2;
}

static int run_success_with_eintr(const char *src, const char *dst,
                                  fault_mode_t mode)
{
    g_fault_mode = mode;
    g_write_calls = 0;
    g_read_calls = 0;
    errno = 0;
    int rc = copy_file(src, dst);
    g_fault_mode = FAULT_NONE;
    return rc == 0 && files_equal(src, dst) == 1;
}

static int test_read_eintr_is_retried(void)
{
    char src[PATH_MAX], dst[PATH_MAX];
    unsigned char data[128U * 1024U];
    memset(data, 0x31, sizeof(data));
    make_path(src, sizeof(src), "read-eintr-source");
    make_path(dst, sizeof(dst), "read-eintr-destination");
    return write_file(src, data, sizeof(data)) == 0 &&
           run_success_with_eintr(src, dst, FAULT_READ_EINTR_ONCE) &&
           g_read_calls >= 2;
}

static int test_write_eintr_is_retried(void)
{
    char src[PATH_MAX], dst[PATH_MAX];
    unsigned char data[128U * 1024U];
    memset(data, 0x72, sizeof(data));
    make_path(src, sizeof(src), "write-eintr-source");
    make_path(dst, sizeof(dst), "write-eintr-destination");
    return write_file(src, data, sizeof(data)) == 0 &&
           run_success_with_eintr(src, dst, FAULT_WRITE_EINTR_ONCE) &&
           g_write_calls >= 2;
}

static int test_raced_symlink_is_rejected_by_open_flags(void)
{
    char target[PATH_MAX], link_path[PATH_MAX], dst[PATH_MAX];
    static const unsigned char data[] = "symlink race target";
    make_path(target, sizeof(target), "raced-symlink-target");
    make_path(link_path, sizeof(link_path), "raced-symlink-source");
    make_path(dst, sizeof(dst), "raced-symlink-destination");
    if (write_file(target, data, sizeof(data) - 1) != 0 ||
        symlink(target, link_path) != 0) {
        return 0;
    }
    /* Pretend lstat saw a regular file; open(O_NOFOLLOW) must catch the swap. */
    if (!run_with_fault(link_path, dst, FAULT_RACED_SYMLINK, ELOOP)) {
        return 0;
    }
    return g_lstat_injected == 1 && path_exists(dst) == 0;
}

static int test_raced_fifo_does_not_block(void)
{
    char fifo_path[PATH_MAX], dst[PATH_MAX];
    make_path(fifo_path, sizeof(fifo_path), "raced-fifo-source");
    make_path(dst, sizeof(dst), "raced-fifo-destination");
    if (mkfifo(fifo_path, 0600) != 0) {
        return 0;
    }
    /* Pretend lstat saw a regular file; O_NONBLOCK must prevent a FIFO hang. */
    if (!run_with_fault(fifo_path, dst, FAULT_RACED_FIFO, ENOTSUP)) {
        return 0;
    }
    return g_lstat_injected == 1 && path_exists(dst) == 0;
}
#endif

static void run_test(const char *name, int (*test_fn)(void))
{
    int ok = test_fn();
    if (ok) {
        ++g_passed;
        printf("[PASS] %s\n", name);
    } else {
        ++g_failed;
        printf("[FAIL] %s (errno=%d: %s)\n", name, errno, strerror(errno));
    }
}

int main(void)
{
    char template_path[] = "/tmp/fsp-file-copy-tests.XXXXXX";
    char *created = mkdtemp(template_path);
    if (created == NULL) {
        perror("mkdtemp");
        return EXIT_FAILURE;
    }
    if (snprintf(g_temp_dir, sizeof(g_temp_dir), "%s", created) < 0) {
        fprintf(stderr, "could not store temporary directory path\n");
        return EXIT_FAILURE;
    }

    run_test("NULL arguments return EINVAL", test_null_arguments);
    run_test("missing source returns ENOENT", test_missing_source);
    run_test("text file contents are copied", test_text_file);
    run_test("binary data including NUL bytes is copied", test_binary_file);
    run_test("empty file is copied", test_empty_file);
    run_test("source access and modification timestamps are preserved",
             test_source_timestamps_are_preserved);
    run_test("large file is copied and receives a distinct inode",
             test_large_file_and_independent_inode);
    run_test("existing destination is unchanged and returns EEXIST",
             test_existing_destination_is_unchanged);
    run_test("symbolic-link source is rejected", test_symlink_rejected);
    run_test("FIFO source is rejected without blocking",
             test_fifo_rejected_without_blocking);
    run_test("directory passed to copy_file is rejected",
             test_non_regular_directory_rejected);
    run_test("destination mode is filtered by process umask",
             test_umask_filters_destination_mode);

#ifdef COPY_TEST_WRAP_SYSCALLS
    run_test("read failure removes partial destination and preserves errno",
             test_read_failure_removes_destination);
    run_test("short write followed by EIO removes partial destination",
             test_short_write_then_failure_removes_destination);
    run_test("destination close failure removes destination",
             test_destination_close_failure_removes_destination);
    run_test("source close failure is reported after complete copy",
             test_source_close_failure_reports_error_but_keeps_complete_copy);
    run_test("read retries after EINTR", test_read_eintr_is_retried);
    run_test("write retries after EINTR", test_write_eintr_is_retried);
    run_test("raced symlink is rejected by O_NOFOLLOW",
             test_raced_symlink_is_rejected_by_open_flags);
    run_test("raced FIFO is rejected without blocking by O_NONBLOCK",
             test_raced_fifo_does_not_block);
#else
    printf("[SKIP] syscall fault-injection tests (GNU-compatible linker --wrap unavailable)\n");
#endif

    remove_test_tree(g_temp_dir);
    printf("\nFile-copy tests: %u passed, %u failed\n", g_passed, g_failed);
    return g_failed == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}