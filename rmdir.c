#include <windows.h>
#include <shellapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <getopt.h>
#include "utils.h"

/**
 * Checks if a directory is empty (contains no files other than "." and "..").
 * @param path The path to the directory.
 * @return 1 if empty, 0 otherwise.
 */
int is_dir_empty(const char *path) {
    WIN32_FIND_DATAA findData;
    char search_path[MAX_PATH];

    snprintf(search_path, sizeof(search_path), "%s\\*", path);

    HANDLE hFind = FindFirstFileA(search_path, &findData);
    if (hFind == INVALID_HANDLE_VALUE) {
        return 1;
    }

    int empty = 1;
    do {
        if (strcmp(findData.cFileName, ".") != 0 && strcmp(findData.cFileName, "..") != 0) {
            empty = 0;
            break;
        }
    } while (FindNextFileA(hFind, &findData));

    FindClose(hFind);
    return empty;
}

/**
 * Gets the parent directory of a given path.
 */
int get_parent_path(const char *path, char *parent_path, size_t buffer_size) {
    char full_path[MAX_PATH];
    if (GetFullPathNameA(path, MAX_PATH, full_path, NULL) == 0) {
        return 0;
    }

    char *last_slash = strrchr(full_path, '\\');
    if (last_slash == NULL) {
        return 0;
    }

    /* If the last slash is the root (e.g., "C:\"), we should not go further. */
    if (last_slash == full_path) {
        return 0;
    }

    size_t len = last_slash - full_path;
    if (len >= buffer_size) {
        return 0;
    }

    strncpy(parent_path, full_path, len);
    parent_path[len] = '\0';

    return 1;
}

/**
 * Core logic for removing a directory.
 */
int remove_dir_logic(const char *path, int recursive_parent, int permanent_delete, int ignore_non_empty) {
    DWORD dwAttrib = GetFileAttributesA(path);
    if (dwAttrib == INVALID_FILE_ATTRIBUTES) {
        if (!ignore_non_empty) {
            fprintf(stderr, "rmdir: cannot remove '%s': No such file or directory\n", path);
        }
        return 1;
    }

    if (!(dwAttrib & FILE_ATTRIBUTE_DIRECTORY)) {
        fprintf(stderr, "rmdir: '%s': Not a directory\n", path);
        return 1;
    }

    if (!is_dir_empty(path)) {
        if (!ignore_non_empty) {
            fprintf(stderr, "rmdir: '%s': Directory not empty\n", path);
            return 1;
        } else {
            /* If ignore-fail-on-non-empty is set, we don't error, but we also don't delete. */
            return 0;
        }
    }

    DWORD flags = FOF_NO_UI;
    int use_recycle_bin = 1;
    if (permanent_delete) {
        use_recycle_bin = 0;
    }

    if (delete_item(path, flags, use_recycle_bin) != 0) {
        fprintf(stderr, "rmdir: cannot remove '%s': Access denied or other error\n", path);
        return 1;
    }

    if (recursive_parent) {
        char parent[MAX_PATH];
        if (get_parent_path(path, parent, MAX_PATH)) {
            return remove_dir_logic(parent, recursive_parent, permanent_delete, ignore_non_empty);
        }
    }

    return 0;
}

#ifdef RECYCLER_UNIFIED
int rmdir_main(int argc, char *argv[]) {
#else
int main(int argc, char *argv[]) {
#endif
    int opt;
    int recursive_parent = 0;
    int permanent_delete = 0;
    int ignore_non_empty = 0;

    static struct option long_options[] = {
        {"help", no_argument, 0, 'h'},
        {"ignore-fail-on-non-empty", no_argument, 0, 'I'},
        {"version", no_argument, 0, 'V'},
        {0, 0, 0, 0}
    };

    while ((opt = getopt_long(argc, argv, "pFIhV", long_options, NULL)) != -1) {
        switch (opt) {
            case 'h':
                printf("Usage: rmdir [-pF] [--ignore-fail-on-non-empty] DIRECTORY...\n");
                printf("\nRemove directories by moving them to the Recycle Bin.\n");
                printf("\nOptions:\n");
                printf("  -p                      remove the directory and all empty ancestors\n");
                printf("  -F                      permanent delete (bypass Recycle Bin)\n");
                printf("  --ignore-fail-on-non-empty\n");
                printf("                          do not error on non-empty directories\n");
                return 0;
            case 'V':
                printf("rmdir v0.1\n");
                return 0;
            case 'p':
                recursive_parent = 1;
                break;
            case 'F':
                permanent_delete = 1;
                break;
            case 'I':
                ignore_non_empty = 1;
                break;
            default:
                fprintf(stderr, "Usage: rmdir [-p] [--ignore-fail-on-non-empty] [-F] DIRECTORY...\n");
                return 1;
        }
    }

    if (optind >= argc) {
        return 0;
    }

    int exit_code = 0;
    for (int i = optind; i < argc; i++) {
        if (remove_dir_logic(argv[i], recursive_parent, permanent_delete, ignore_non_empty) != 0) {
            exit_code = 1;
        }
    }

    return exit_code;
}
