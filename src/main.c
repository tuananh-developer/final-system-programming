#include "copy.h"

#include <stdio.h>
#include <stdlib.h>

typedef struct {
    int apply_to_all;
} prompt_context;

static copy_conflict_action ask_about_conflict(
    const char *src,
    const char *dst,
    void *opaque
)
{
    prompt_context *context = (prompt_context *)opaque;
    char answer[32];

    if (context != NULL && context->apply_to_all > 0) {
        return COPY_CONFLICT_OVERWRITE;
    }
    if (context != NULL && context->apply_to_all < 0) {
        return COPY_CONFLICT_SKIP;
    }

    for (;;) {
        fprintf(stderr, "\nA file with the same name already exists.\n");
        fprintf(stderr, "  Source      : %s\n", src);
        fprintf(stderr, "  Destination : %s\n", dst);
        fprintf(
            stderr,
            "[o]verwrite, [s]kip, [a]overwrite all, "
            "[n]skip all, [c]ancel? "
        );

        if (fgets(answer, sizeof(answer), stdin) == NULL) {
            return COPY_CONFLICT_CANCEL;
        }

        switch (answer[0]) {
        case 'o':
        case 'O':
            return COPY_CONFLICT_OVERWRITE;
        case 's':
        case 'S':
            return COPY_CONFLICT_SKIP;
        case 'a':
        case 'A':
            if (context != NULL) {
                context->apply_to_all = 1;
            }
            return COPY_CONFLICT_OVERWRITE;
        case 'n':
        case 'N':
            if (context != NULL) {
                context->apply_to_all = -1;
            }
            return COPY_CONFLICT_SKIP;
        case 'c':
        case 'C':
        case 'q':
        case 'Q':
            return COPY_CONFLICT_CANCEL;
        default:
            fprintf(stderr, "Please choose o, s, a, n, or c.\n");
            break;
        }
    }
}

int main(int argc, char *argv[])
{
    if (argc != 3) {
        fprintf(
            stderr,
            "Usage: %s <source> <destination>\n"
            "A directory copied to an existing directory is placed there "
            "under its source name.\n"
            "Conflicting files prompt for overwrite, skip, or cancel.\n",
            argv[0]
        );
        return EXIT_FAILURE;
    }

    prompt_context context = {0};

    if (copy_path_interactive(
            argv[1],
            argv[2],
            ask_about_conflict,
            &context
        ) == -1) {
        perror("Copy failed");
        return EXIT_FAILURE;
    }

    printf("Copy completed successfully.\n");
    printf("Source      : %s\n", argv[1]);
    printf("Destination : %s\n", argv[2]);

    return EXIT_SUCCESS;
}
