#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include <shellapi.h>
#include <unistd.h>
#include <getopt.h>
#include "utils.h"

#ifdef ENABLE_FORCE_DELETE
#define OPT_STRING "irfRFVh"
#define USAGE_STRING "rm [-irfF] FILE..."
#else
#define OPT_STRING "irfRVh"
#define USAGE_STRING "rm [-irf] FILE..."
#endif

#define DOT_OR_DOTDOT(s) ((s)[0] == '.' && (((s)[1] == '\0') || (((s)[1] == '.') && ((s)[2] == '\0'))))

#ifdef RECYCLER_UNIFIED
int rm_main(int argc, char *argv[]) {
#else
int main(int argc, char *argv[]) {
#endif
    int opt;
    int interactive = 0;
    int force = 0;
    int recursive = 0;
    int permanent_delete = 0;
    int show_help = 0;

    static struct option long_options[] = {
        {"help", no_argument, 0, 'h'},
#ifdef ENABLE_FORCE_DELETE
        {"version", no_argument, 0, 'V'},
#else
        {"version", no_argument, 0, 'V'},
#endif
        {0, 0, 0, 0}
    };

    while ((opt = getopt_long(argc, argv, OPT_STRING, long_options, NULL)) != -1) {
        switch (opt) {
            case 'h':
                show_help = 1;
                break;
            case 'V':
                printf("rm v0.1\n");
                return 0;
            case 'i':
                interactive = 1;
                break;
            case 'f':
                force = 1;
                break;
            case 'r':
            case 'R':
                recursive = 1;
                break;
            case 'F':
#ifdef ENABLE_FORCE_DELETE
                permanent_delete = 1;
                break;
#else
                break;
#endif
            default:
                fprintf(stderr, "usage: %s\n", USAGE_STRING);
                return 1;
        }
    }

    if (show_help) {
        printf("usage: %s\n", USAGE_STRING);
        printf("\nMove files and directories to the Recycle Bin.\n");
        printf("\nOptions:\n");
        printf("  -i       prompt before removing each file\n");
        printf("  -f       never prompt; ignore nonexistent files\n");
        printf("  -r, -R   recurse into directories\n");
#ifdef ENABLE_FORCE_DELETE
        printf("  -F       permanent delete (bypass Recycle Bin)\n");
#endif
        return 0;
    }

    if (optind >= argc) {
        return 0;
    }

    int exit_code = 0;

    for (int i = optind; i < argc; i++) {
        const char *filename = argv[i];

        /* Check for "." or ".." */
        const char *base = strrchr(filename, '/');
        if (base == NULL) base = strrchr(filename, '\\');
        if (base == NULL) base = filename;
        else base++;

        if (DOT_OR_DOTDOT(base)) {
            fprintf(stderr, "rm: cannot remove '%s': can't remove '.' or '..'\n", filename);
            exit_code = 1;
            continue;
        }

        /* Check if the file/directory exists */
        DWORD dwAttrib = GetFileAttributesA(filename);
        if (dwAttrib == INVALID_FILE_ATTRIBUTES) {
            if (!force) {
                fprintf(stderr, "rm: cannot remove '%s': No such file or directory\n", filename);
                exit_code = 1;
            }
            continue;
        }

        /* Handle directory vs file for the -r flag */
        BOOL is_directory = (dwAttrib & FILE_ATTRIBUTE_DIRECTORY);
        if (is_directory && !recursive) {
            fprintf(stderr, "rm: cannot remove '%s': Is a directory (use -r)\n", filename);
            exit_code = 1;
            continue;
        }

        /* Handle interactive mode */
        if (interactive && !force && !permanent_delete) {
            printf("remove '%s'? (y/n) ", filename);
            fflush(stdout);
            char response = getchar();
            if (response == EOF) {
                continue;  /* treat EOF as 'no' */
            }
            int c;
            while ((c = getchar()) != '\n' && c != EOF) { /* discard */ }

            if (response != 'y' && response != 'Y') {
                continue;
            }
        }

        /* Prepare flags for SHFileOperationA */
        DWORD flags = FOF_NO_UI;
        int use_recycle_bin = 1;

        if (permanent_delete) {
            use_recycle_bin = 0;
        }

        if (delete_item(filename, flags, use_recycle_bin) != 0) {
            fprintf(stderr, "rm: cannot remove '%s': Access denied or other error\n", filename);
            exit_code = 1;
        }
    }

    return exit_code;
}
