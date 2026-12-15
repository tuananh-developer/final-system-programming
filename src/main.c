#define _POSIX_C_SOURCE 200809L

#include "copy.h"
#include "metadata.h"

#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

typedef enum {
    CONFLICT_OVERWRITE,
    CONFLICT_PROMPT,
    CONFLICT_SKIP
} conflict_policy;

typedef struct {
    conflict_policy policy;
    int apply_to_all;
    int update_only;
    int skipped;
} prompt_context;

static copy_conflict_action ask_about_conflict(
    const char *src,
    const char *dst,
    void *opaque
)
{
    prompt_context *context = (prompt_context *)opaque;
    char answer[32];

    if (context->update_only) {
        struct stat source_info, destination_info;
        if (stat(src, &source_info) < 0 || stat(dst, &destination_info) < 0) {
            return COPY_CONFLICT_CANCEL;
        }
        if (source_info.st_mtim.tv_sec < destination_info.st_mtim.tv_sec ||
            (source_info.st_mtim.tv_sec == destination_info.st_mtim.tv_sec &&
             source_info.st_mtim.tv_nsec <= destination_info.st_mtim.tv_nsec)) {
            context->skipped = 1;
            return COPY_CONFLICT_SKIP;
        }
    }

    if (context->policy == CONFLICT_SKIP) {
        context->skipped = 1;
        return COPY_CONFLICT_SKIP;
    }
    if (context->policy == CONFLICT_OVERWRITE) {
        return COPY_CONFLICT_OVERWRITE;
    }
    if (context->apply_to_all > 0) {
        return COPY_CONFLICT_OVERWRITE;
    }
    if (context->apply_to_all < 0) {
        context->skipped = 1;
        return COPY_CONFLICT_SKIP;
    }

    for (;;) {
        fprintf(stderr, "\nA file with the same name already exists.\n");
        fprintf(stderr, "  Source      : %s\n", src);
        fprintf(stderr, "  Destination : %s\n", dst);
        fprintf(stderr,
            "[o]verwrite, [s]kip, [a]overwrite all, [n]skip all, [c]ancel? ");

        if (fgets(answer, sizeof(answer), stdin) == NULL) {
            return COPY_CONFLICT_CANCEL;
        }

        switch (answer[0]) {
        case 'o': case 'O':
            return COPY_CONFLICT_OVERWRITE;
        case 's': case 'S':
            context->skipped = 1;
            return COPY_CONFLICT_SKIP;
        case 'a': case 'A':
            context->apply_to_all = 1;
            return COPY_CONFLICT_OVERWRITE;
        case 'n': case 'N':
            context->apply_to_all = -1;
            context->skipped = 1;
            return COPY_CONFLICT_SKIP;
        case 'c': case 'C': case 'q': case 'Q':
            return COPY_CONFLICT_CANCEL;
        default:
            fprintf(stderr, "Please choose o, s, a, n, or c.\n");
            break;
        }
    }
}

static const char *base_name(const char *path)
{
    size_t length = strlen(path);
    while (length > 1 && path[length - 1] == '/') {
        --length;
    }

    size_t start = length;
    while (start > 0 && path[start - 1] != '/') {
        --start;
    }
    if (start == length) {
        return NULL;
    }
    return path + start;
}

static char *target_path_for(const char *source, const char *destination)
{
    struct stat info;
    if (stat(destination, &info) < 0 || !S_ISDIR(info.st_mode)) {
        return strdup(destination);
    }

    const char *name = base_name(source);
    if (name == NULL || *name == '\0') {
        errno = EINVAL;
        return NULL;
    }

    size_t parent_length = strlen(destination);
    size_t name_length = strlen(name);
    size_t separator = parent_length > 0 && destination[parent_length - 1] != '/' ? 1U : 0U;
    if (parent_length > SIZE_MAX - separator - name_length - 1) {
        errno = ENAMETOOLONG;
        return NULL;
    }

    char *result = malloc(parent_length + separator + name_length + 1);
    if (result == NULL) {
        return NULL;
    }
    memcpy(result, destination, parent_length);
    size_t offset = parent_length;
    if (separator != 0) {
        result[offset++] = '/';
    }
    memcpy(result + offset, name, name_length);
    result[offset + name_length] = '\0';
    return result;
}

static void usage(FILE *stream, const char *program)
{
    fprintf(stream,
        "Usage: %s [OPTION]... SOURCE... DESTINATION\n"
        "Copy SOURCE(s) to DESTINATION. Directories are copied recursively.\n\n"
        "Options:\n"
        "  -i              prompt before overwriting\n"
        "  -n              do not overwrite an existing file\n"
        "  -f              overwrite without prompting (default)\n"
        "  -u              copy only when SOURCE is newer than DESTINATION\n"
        "  -v              explain what is being done\n"
        "  -R, -r          accepted for recursive-copy compatibility\n"
        "  -a, --archive   preserve ownership, mode, xattrs/ACLs and hard links\n"
        "  -p              same as --archive in this implementation\n"
        "      --preserve=all  same as --archive\n"
        "      --help      display this help and exit\n"
        "      --version   display version information and exit\n",
        program);
}

static int parse_short_options(const char *arg, prompt_context *context,
                               int *verbose, int *archive)
{
    for (size_t i = 1; arg[i] != '\0'; ++i) {
        switch (arg[i]) {
        case 'i':
            context->policy = CONFLICT_PROMPT;
            break;
        case 'n':
            context->policy = CONFLICT_SKIP;
            break;
        case 'f':
            context->policy = CONFLICT_OVERWRITE;
            break;
        case 'u':
            context->update_only = 1;
            break;
        case 'v':
            *verbose = 1;
            break;
        case 'R':
        case 'r':
            break;
        case 'a':
        case 'p':
            *archive = 1;
            break;
        default:
            errno = EINVAL;
            return -1;
        }
    }
    return 0;
}

int main(int argc, char *argv[])
{
    prompt_context context = {CONFLICT_OVERWRITE, 0, 0, 0};
    int verbose = 0;
    int archive = 0;
    int end_options = 0;
    char **operands = calloc((size_t)argc, sizeof(*operands));
    if (operands == NULL) {
        perror("calloc");
        return EXIT_FAILURE;
    }

    int operand_count = 0;
    for (int i = 1; i < argc; ++i) {
        const char *arg = argv[i];

        if (!end_options && strcmp(arg, "--") == 0) {
            end_options = 1;
            continue;
        }
        if (!end_options && strcmp(arg, "--help") == 0) {
            usage(stdout, argv[0]);
            free(operands);
            return EXIT_SUCCESS;
        }
        if (!end_options && strcmp(arg, "--version") == 0) {
            puts("final_system_programming 0.2.0");
            free(operands);
            return EXIT_SUCCESS;
        }
        if (!end_options &&
            (strcmp(arg, "--archive") == 0 ||
             strcmp(arg, "--preserve=all") == 0)) {
            archive = 1;
            continue;
        }
        if (!end_options && strcmp(arg, "--no-clobber") == 0) {
            context.policy = CONFLICT_SKIP;
            continue;
        }
        if (!end_options && strcmp(arg, "--interactive") == 0) {
            context.policy = CONFLICT_PROMPT;
            continue;
        }
        if (!end_options && strcmp(arg, "--verbose") == 0) {
            verbose = 1;
            continue;
        }
        if (!end_options && strcmp(arg, "--update") == 0) {
            context.update_only = 1;
            continue;
        }
        if (!end_options && strcmp(arg, "--recursive") == 0) {
            continue;
        }
        if (!end_options && arg[0] == '-' && arg[1] != '\0') {
            if (parse_short_options(arg, &context, &verbose, &archive) < 0) {
                fprintf(stderr, "%s: invalid option -- '%s'\n", argv[0], arg);
                usage(stderr, argv[0]);
                free(operands);
                return EXIT_FAILURE;
            }
            continue;
        }
        operands[operand_count++] = argv[i];
    }

    if (operand_count < 2) {
        usage(stderr, argv[0]);
        free(operands);
        return EXIT_FAILURE;
    }

    const char *destination = operands[operand_count - 1];
    int source_count = operand_count - 1;
    struct stat destination_info;
    int destination_is_directory =
        stat(destination, &destination_info) == 0 &&
        S_ISDIR(destination_info.st_mode);

    if (source_count > 1 && !destination_is_directory) {
        fprintf(stderr,
            "%s: when more than one SOURCE is specified, DESTINATION must be a directory\n",
            argv[0]);
        free(operands);
        return EXIT_FAILURE;
    }

    preserve_metadata_reset();
    int exit_status = EXIT_SUCCESS;

    for (int i = 0; i < source_count; ++i) {
        const char *source = operands[i];
        context.skipped = 0;
        char *actual_target = target_path_for(source, destination);
        if (actual_target == NULL) {
            fprintf(stderr, "%s: cannot resolve destination for '%s': %s\n",
                argv[0], source, strerror(errno));
            exit_status = EXIT_FAILURE;
            continue;
        }

        if (copy_path_interactive(source, destination,
                ask_about_conflict, &context) < 0) {
            fprintf(stderr, "%s: cannot copy '%s' to '%s': %s\n",
                argv[0], source, destination, strerror(errno));
            free(actual_target);
            exit_status = EXIT_FAILURE;
            continue;
        }

        if (archive && !context.skipped &&
            preserve_metadata_tree(source, actual_target) < 0) {
            fprintf(stderr,
                "%s: cannot preserve metadata for '%s': %s\n",
                argv[0], source, strerror(errno));
            exit_status = EXIT_FAILURE;
        }

        if (verbose) {
            printf("'%s' -> '%s'\n", source, actual_target);
        }
        free(actual_target);
    }

    preserve_metadata_reset();
    free(operands);
    return exit_status;
}
