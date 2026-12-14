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

static int fail_next_read;

#ifdef COPY_TEST_WRAP_SYSCALLS
ssize_t __real_read(int fd, void *buffer, size_t count);

ssize_t __wrap_read(int fd, void *buffer, size_t count)
{
    if (fail_next_read) {
        fail_next_read = 0;
        errno = EIO;
        return -1;
    }
    return __real_read(fd, buffer, count);
}
#endif

static int remove_tree(const char *path)
{
    struct stat info;
    if (lstat(path, &info) < 0) {
        return errno == ENOENT ? 0 : -1;
    }

    if (!S_ISDIR(info.st_mode)) {
        return unlink(path);
    }

    (void)chmod(path, 0700);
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
        int length = snprintf(child, sizeof(child), "%s/%s",
                              path, entry->d_name);
        if (length < 0 || (size_t)length >= sizeof(child) ||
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

static int write_source_file(const char *path)
{
    static const char payload[] =
        "This payload triggers the injected read failure during recursion.";
    int fd = open(path, O_WRONLY | O_CREAT | O_EXCL, 0600);
    if (fd < 0) {
        return -1;
    }

    size_t offset = 0;
    while (offset < sizeof(payload) - 1) {
        ssize_t written = write(fd, payload + offset,
                                sizeof(payload) - 1 - offset);
        if (written < 0) {
            if (errno == EINTR) {
                continue;
            }
            int saved_errno = errno;
            (void)close(fd);
            errno = saved_errno;
            return -1;
        }
        if (written == 0) {
            (void)close(fd);
            errno = EIO;
            return -1;
        }
        offset += (size_t)written;
    }

    return close(fd);
}

int main(void)
{
#ifndef COPY_TEST_WRAP_SYSCALLS
    puts("[SKIP] directory rollback fault injection requires Linux and GNU ld --wrap");
    return EXIT_SUCCESS;
#else
    char root_template[] = "/tmp/fsp-directory-rollback.XXXXXX";
    char *root = mkdtemp(root_template);
    char source[4096], source_file[4096], destination[4096];
    int ok = 0;

    if (root == NULL) {
        perror("mkdtemp");
        return EXIT_FAILURE;
    }

    int source_length = snprintf(source, sizeof(source), "%s/source", root);
    int file_length = snprintf(source_file, sizeof(source_file),
                               "%s/source/data.bin", root);
    int destination_length = snprintf(destination, sizeof(destination),
                                      "%s/destination", root);
    if (source_length < 0 || (size_t)source_length >= sizeof(source) ||
        file_length < 0 || (size_t)file_length >= sizeof(source_file) ||
        destination_length < 0 ||
        (size_t)destination_length >= sizeof(destination) ||
        mkdir(source, 0700) < 0 ||
        write_source_file(source_file) < 0) {
        perror("test setup");
        (void)remove_tree(root);
        return EXIT_FAILURE;
    }

    fail_next_read = 1;
    errno = 0;
    int result = copy_directory(source, destination);
    int copy_errno = errno;
    fail_next_read = 0;

    struct stat destination_info;
    int destination_was_removed =
        lstat(destination, &destination_info) < 0 && errno == ENOENT;

    ok = result == -1 && copy_errno == EIO && destination_was_removed;
    if (!ok) {
        fprintf(stderr,
                "[FAIL] copy_directory should return EIO and remove its new tree "
                "(result=%d errno=%d removed=%d)\n",
                result, copy_errno, destination_was_removed);
    } else {
        puts("[PASS] recursive copy failure removes the newly created destination tree");
    }

    if (remove_tree(root) < 0) {
        perror("cleanup test root");
        ok = 0;
    }

    return ok ? EXIT_SUCCESS : EXIT_FAILURE;
#endif
}
