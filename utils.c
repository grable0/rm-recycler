/*
 * utils.c — shared utilities for rm-recycler.
 *
 * Provides delete_item() (used by rm.c and rmdir.c) and
 * human_size() (used by empty.c and undo.c).
 */

#include <windows.h>
#include <shellapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------------------ */
/* Move a file/directory to the Recycle Bin (or delete permanently).  */
/* ------------------------------------------------------------------ */

int delete_item(const char *path, DWORD flags, int use_recycle_bin) {
    SHFILEOPSTRUCTA fileOp;
    memset(&fileOp, 0, sizeof(fileOp));
    fileOp.wFunc = FO_DELETE;

    fileOp.fFlags = flags;
    if (use_recycle_bin) {
        fileOp.fFlags |= FOF_ALLOWUNDO;
    }

    /* SHFileOperation requires a double-null terminated string for the pFrom field. */
    size_t path_len = strlen(path);
    char *pFrom = (char *)malloc(path_len + 2);
    if (pFrom == NULL) {
        return -1;
    }

    strcpy(pFrom, path);
    pFrom[path_len] = '\0';
    pFrom[path_len + 1] = '\0';

    fileOp.pFrom = pFrom;
    fileOp.pTo = NULL;
    fileOp.hwnd = NULL;

    int result = SHFileOperationA(&fileOp);
    free(pFrom);
    return result;
}

/* ------------------------------------------------------------------ */
/* Format a byte count as a human-readable string (e.g. "1.5 GB").    */
/* ------------------------------------------------------------------ */

char *human_size(__int64 bytes) {
    const char *units[] = {"B", "KB", "MB", "GB", "TB"};
    double size = (double)bytes;
    int unit = 0;

    while (size >= 1024.0 && unit < (int)(sizeof(units) / sizeof(units[0]) - 1)) {
        size /= 1024.0;
        unit++;
    }

    char *out = (char *)malloc(32);
    if (out == NULL) {
        return out;
    }

    if (unit == 0) {
        snprintf(out, 32, "%lld B", (long long)bytes);
    } else {
        snprintf(out, 32, "%.1f %s", size, units[unit]);
    }
    return out;
}
