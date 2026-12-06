/*
 * recycler — unified CLI tool for rm, rmdir, undo, empty.
 *
 * Invoker detection: if the executable is named rm/rmdir/undo/empty
 * (or rm.exe/rmdir.exe/undo.exe/empty.exe), it forwards directly to
 * that tool's main function with no arguments stripped.
 *
 * Subcommand mode: if named anything else (e.g. recycler.exe), the
 * first argument is treated as a subcommand (rm, rmdir, undo, empty)
 * and the remaining arguments are forwarded to the matching tool.
 *
 * Usage:
 *   recycler.exe rm [-irf] FILE...
 *   recycler.exe rmdir [-pFIhV] DIR...
 *   recycler.exe undo [-lahaqgG:S:t:C] [SELECTOR]...
 *   recycler.exe empty [-hqfV]
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include <shellapi.h>
#include <unistd.h>

/* Declare each tool's entry point. */
extern int rm_main(int argc, char *argv[]);
extern int rmdir_main(int argc, char *argv[]);
extern int undo_main(int argc, char *argv[]);
extern int empty_main(int argc, char *argv[]);

/* Extract the base name from a path (everything after the last / or \).
 * Strips .exe extension if present. Returns pointer to static buffer. */
static const char *basename(const char *path) {
    static char buf[260];
    const char *base = path;
    for (; *path; path++) {
        if (*path == '/' || *path == '\\') {
            base = path + 1;
        }
    }
    /* Copy base name to buffer */
    strncpy(buf, base, sizeof(buf) - 1);
    buf[sizeof(buf) - 1] = '\0';

    /* Strip trailing .exe if present */
    char *dot = strrchr(buf, '.');
    if (dot && strcmp(dot, ".exe") == 0) {
        *dot = '\0';
    }
    return buf;
}

/* Print usage for the combined tool. */
static void print_usage(void) {
    printf("recycler — unified recycle bin manager\n"
           "\n"
           "Usage: recycler <subcommand> [options] [arguments]\n"
           "\n"
           "Subcommands:\n"
           "  rm       Move files to the Recycle Bin\n"
           "  rmdir    Move directories to the Recycle Bin\n"
           "  undo     Restore items from the Recycle Bin\n"
           "  empty    Empty the Recycle Bin\n"
           "\n"
           "Run 'recycler <subcommand> -h' for subcommand help.\n");
}

int main(int argc, char *argv[]) {
    const char *name = basename(argv[0]);

    /* Invoker detection: if named after a tool, forward directly.
     * Case-insensitive comparison (Windows filenames are case-insensitive). */
    if (_stricmp(name, "rm") == 0) {
        return rm_main(argc, argv);
    }
    if (_stricmp(name, "rmdir") == 0) {
        return rmdir_main(argc, argv);
    }
    if (_stricmp(name, "undo") == 0) {
        return undo_main(argc, argv);
    }
    if (_stricmp(name, "empty") == 0) {
        return empty_main(argc, argv);
    }

    /* Subcommand mode: first argument is the subcommand. */
    if (argc < 2) {
        print_usage();
        return 1;
    }

    /* Check for help flags before treating as subcommand. */
    if (strcmp(argv[1], "--help") == 0 || strcmp(argv[1], "-h") == 0) {
        print_usage();
        return 0;
    }

    const char *subcmd = argv[1];

    /* Shift argv[2..] left by one (in-place, no allocation).
     * After shift: argv[0]=program name, argv[1..]=real args, argv[argc-1]=NULL */
    for (int i = 1; i < argc - 1; i++) {
        argv[i] = argv[i + 1];
    }
    argv[argc - 1] = NULL;  /* null-terminate */

    /* argc is now original argc - 1 (program name + real args) */
    int subcmd_argc = argc - 1;

    if (_stricmp(subcmd, "rm") == 0) {
        return rm_main(subcmd_argc, argv);
    }
    if (_stricmp(subcmd, "rmdir") == 0) {
        return rmdir_main(subcmd_argc, argv);
    }
    if (_stricmp(subcmd, "undo") == 0) {
        return undo_main(subcmd_argc, argv);
    }
    if (_stricmp(subcmd, "empty") == 0) {
        return empty_main(subcmd_argc, argv);
    }

    /* Unknown subcommand. */
    printf("recycler: '%s': unknown subcommand\n", subcmd);
    return 1;
}
