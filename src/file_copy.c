#define _POSIX_C_SOURCE 200809L

#include "copy.h"

#include <errno.h>
#include <fcntl.h>
#include <stddef.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#define COPY_BUF_SIZE 65536

static int write_full(int fd, const unsigned char *buf, size_t len)
{
    size_t off = 0;

    while (off < len) {
        ssize_t n = write(fd, buf + off, len - off);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            return -1;
        }
        if (n == 0) {
            errno = EIO;
            return -1;
        }
        off += (size_t)n;
    }

    return 0;
}

static void cleanup_and_fail(int saved_errno,
                             unsigned char *buf,
                             int dst_fd,
                             int src_fd,
                             const char *dst,
                             int should_unlink_dst)
{
    free(buf);

    if (dst_fd >= 0) {
        (void)close(dst_fd);
    }
    if (src_fd >= 0) {
        (void)close(src_fd);
    }
    if (should_unlink_dst && dst != NULL) {
        (void)unlink(dst);
    }

    errno = saved_errno;
}

int copy_file(const char *src, const char *dst)
{
    if (src == NULL || dst == NULL) {
        errno = EINVAL;
        return -1;
    }

    struct stat st;
    if (lstat(src, &st) != 0) {
        return -1;
    }

    if (!S_ISREG(st.st_mode)) {
        errno = ENOTSUP;
        return -1;
    }

    struct stat dst_st;
    if (lstat(dst, &dst_st) == 0) {
        errno = EEXIST;
        return -1;
    }
    if (errno != ENOENT) {
        return -1;
    }

    int src_fd = open(src, O_RDONLY | O_NOFOLLOW | O_NONBLOCK);
    if (src_fd < 0) {
        return -1;
    }

    struct stat fd_st;
    if (fstat(src_fd, &fd_st) != 0) {
        int saved_errno = errno;
        cleanup_and_fail(saved_errno, NULL, -1, src_fd, dst, 0);
        return -1;
    }
    if (!S_ISREG(fd_st.st_mode)) {
        cleanup_and_fail(ENOTSUP, NULL, -1, src_fd, dst, 0);
        return -1;
    }

    int status_flags = fcntl(src_fd, F_GETFL);
    if (status_flags < 0 ||
        fcntl(src_fd, F_SETFL, status_flags & ~O_NONBLOCK) != 0) {
        int saved_errno = errno;
        cleanup_and_fail(saved_errno, NULL, -1, src_fd, dst, 0);
        return -1;
    }

    mode_t mode = fd_st.st_mode & 0777;
    int dst_fd = open(dst, O_WRONLY | O_CREAT | O_EXCL, mode);
    if (dst_fd < 0) {
        int saved_errno = errno;
        cleanup_and_fail(saved_errno, NULL, -1, src_fd, dst, 0);
        return -1;
    }

    unsigned char *buf = (unsigned char *)malloc(COPY_BUF_SIZE);
    if (buf == NULL) {
        int saved_errno = errno;
        cleanup_and_fail(saved_errno, NULL, dst_fd, src_fd, dst, 1);
        return -1;
    }

    int rc = 0;
    for (;;) {
        ssize_t r = read(src_fd, buf, COPY_BUF_SIZE);
        if (r < 0) {
            if (errno == EINTR) {
                continue;
            }
            rc = -1;
            break;
        }
        if (r == 0) {
            break;
        }
        if (write_full(dst_fd, buf, (size_t)r) != 0) {
            rc = -1;
            break;
        }
    }

    if (rc == 0) {
        struct timespec source_times[2] = {
            fd_st.st_atim,
            fd_st.st_mtim
        };
        if (futimens(dst_fd, source_times) < 0) {
            rc = -1;
        }
    }

    if (rc != 0) {
        int saved_errno = errno;
        cleanup_and_fail(saved_errno, buf, dst_fd, src_fd, dst, 1);
        return -1;
    }

    free(buf);

    if (close(dst_fd) != 0) {
        int saved_errno = errno;
        cleanup_and_fail(saved_errno, NULL, -1, src_fd, dst, 1);
        return -1;
    }

    if (close(src_fd) != 0) {
        int saved_errno = errno;
        errno = saved_errno;
        return -1;
    }

    return 0;
}
