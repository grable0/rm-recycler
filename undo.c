/*
 * undo.c -- restore (un-delete) items from the Windows Recycle Bin.
 *
 * Part of rm-recycler: a re-implementation that reverses what rm/rmdir do.
 * Because those tools move files into the Recycle Bin with FOF_ALLOWUNDO, restoring is a
 * matter of reading the Recycle Bin and moving entries back to their original paths.
 *
 * Usage (no subcommands):
 *   undo [PATH | INDEX]            restore one item (default mode)
 *       [--tag TAG]                restore every item in that deletion-time group (case-insensitive)
 *   undo -l [FILTER]               list items in the Recycle Bin
 *         [--granularity {day,hour,minute}]  default: hour
 *         [--sort {time,size,name}]          default: time (newest first)
 *         [--grouped]                 print per-tag counts alongside the listing
 *
 * This is a single self-contained file built through the project Makefile.
 */

#define COBJMACROS
#include <windows.h>
#include <shellapi.h>
#include <initguid.h>
#include <shlobj.h>
#include <shlguid.h>
#include <objbase.h>
#include <sddl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <getopt.h>
#include "utils.h"

#ifdef UNDO_INTERACTIVE_MODE
#include <conio.h>
#include <signal.h>
#include <stdarg.h>
#endif

/* ------------------------------------------------------------------ */
/* Color support.                                                     */
/* ------------------------------------------------------------------ */

/* Color mode: 0 = never, 1 = always, 2 = auto (detect terminal). */
static int g_color_mode = 0;
#ifdef UNDO_INTERACTIVE_MODE
/* Inline mode: 0 = never, 1 = always, 2 = auto (default). */
static int g_inline_mode = 2;
/* Whether we are currently in inline mode (set during interactive_restore). */
static int g_inline_active = 0;
#endif
static int g_quiet_mode = 0;

/* ANSI escape sequences. */
#define ANSI_RESET  "\x1b[0m"
#define ANSI_BOLD   "\x1b[1m"
#define ANSI_BOLD_OFF  "\x1b[22m"
#define ANSI_CURSOR_HIDE  "\x1b[?25l"
#define ANSI_CURSOR_SHOW  "\x1b[?25h"
#define ANSI_CURSOR_SAVE  "\x1b" "7"      /* ESC 7 — save cursor position */
#define ANSI_CURSOR_RESTORE "\x1b" "8"    /* ESC 8 — restore cursor position */
#define ANSI_RESET_ALL  "\x1b[0m"
#define ANSI_ALT_SCREEN  "\x1b[?1049h"
#define ANSI_NORMAL_SCREEN  "\x1b[?1049l"

#define ANSI_UNDER  "\x1b[4m"

#ifdef UNDO_INTERACTIVE_MODE
/* Interactive mode color scheme — named by semantic purpose.
 * Change these to adjust the look in one place. */

/* Selector (cursor position) — light gray background, dark text */
#define SCHEME_SELECTOR_BG   "\x1b[48;5;250m\x1b[30m"
/* Selected items — dark gray background, light text */
#define SCHEME_SELECTED_BG   "\x1b[48;5;235m\x1b[39m"
/* Reset backgrounds / foregrounds */
#define SCHEME_RESET_BG      "\x1b[49m"
#define SCHEME_RESET_FG      "\x1b[39m"
#endif

/* One color per group (26 groups max, A-Z).
 *
 * Uses the 16 standard ANSI colors (16-color cube).  Only the 12
 * chromatic colors are used (no black or grays).  The sequence
 * alternates hue and brightness so that every consecutive pair is
 * visually distinct — minimum Euclidean distance in RGB space is
 * 103 (out of a maximum of 234). */
static const char *group_colors[] = {
    "\x1b[31m",  /*  1: dark red         A */
    "\x1b[92m",  /* 10: bright green     B */
    "\x1b[34m",  /*  4: dark blue        C */
    "\x1b[93m",  /* 11: bright yellow    D */
    "\x1b[36m",  /*  6: dark cyan        E */
    "\x1b[95m",  /* 13: bright magenta   F */
    "\x1b[33m",  /*  3: dark yellow      G */
    "\x1b[96m",  /* 14: bright cyan      H */
    "\x1b[35m",  /*  5: dark magenta     I */
    "\x1b[91m",  /*  9: bright red       J */
    "\x1b[32m",  /*  2: dark green       K */
    "\x1b[94m",  /* 12: bright blue      L */
    "\x1b[91m",  /*  9: bright red       M */
    "\x1b[32m",  /*  2: dark green       N */
    "\x1b[96m",  /* 14: bright cyan      O */
    "\x1b[35m",  /*  5: dark magenta     P */
    "\x1b[92m",  /* 10: bright green     Q */
    "\x1b[31m",  /*  1: dark red         R */
    "\x1b[94m",  /* 12: bright blue      S */
    "\x1b[33m",  /*  3: dark yellow      T */
    "\x1b[95m",  /* 13: bright magenta   U */
    "\x1b[36m",  /*  6: dark cyan        V */
    "\x1b[93m",  /* 11: bright yellow    W */
    "\x1b[34m",  /*  4: dark blue        X */
    "\x1b[31m",  /*  1: dark red         Y */
    "\x1b[92m",  /* 10: bright green     Z */
};

/* How many distinct colors in group_colors. */
#define GROUP_COLOR_COUNT ((int)(sizeof(group_colors) / sizeof(group_colors[0])))

/* Return 1 if color output is enabled. */
static int color_enabled(void) {
    if (g_color_mode == 0) return 0;
    if (g_color_mode == 1) return 1;
    /* auto: check if stdout is a console. */
    HANDLE stdout_handle = GetStdHandle(STD_OUTPUT_HANDLE);
    if (stdout_handle == INVALID_HANDLE_VALUE) return 0;
    DWORD mode = 0;
    if (!GetConsoleMode(stdout_handle, &mode)) return 0;
    return 1;
}

/* Get the ANSI color for a group tag (0 means untagged). */
static const char *group_color(char tag) {
    if (!color_enabled() || tag < 'A' || tag > 'Z') {
        return NULL;
    }
    return group_colors[(unsigned char)(tag - 'A') % GROUP_COLOR_COUNT];
}

/* Parse --color argument. Returns 0=never, 1=always, 2=auto, -1 on error. */
static int parse_color(const char *arg) {
    if (strcasecmp(arg, "never") == 0) return 0;
    if (strcasecmp(arg, "always") == 0) return 1;
    if (strcasecmp(arg, "auto") == 0) return 2;
    return -1;
}

#ifdef UNDO_INTERACTIVE_MODE
/* Parse --inline argument. Returns 0=never, 1=always, 2=auto, -1 on error. */
static int parse_inline(const char *arg) {
    if (strcasecmp(arg, "never") == 0) return 0;
    if (strcasecmp(arg, "always") == 0) return 1;
    if (strcasecmp(arg, "auto") == 0) return 2;
    return -1;
}
#endif

/* ------------------------------------------------------------------ */
/* Helpers.                                                           */
/* ------------------------------------------------------------------ */

/* Convert a deletion FILETIME to local time components. */
static BOOL filetime_to_local(const FILETIME *ft, SYSTEMTIME *st) {
    if (ft == NULL || st == NULL) {
        return FALSE;
    }

    /* FILETIME is 100ns intervals since 1601 UTC; convert to local time. */
    FILETIME local_ft;
    if (!FileTimeToLocalFileTime(ft, &local_ft)) {
        return FALSE;
    }
    return FileTimeToSystemTime(&local_ft, st);
}

/* Parse a tag argument of the form #A. Returns the letter (0 if not a tag). */
static char parse_tag(const char *arg) {
    if (arg == NULL) return 0;
    if (arg[0] != '#') return 0;
    char c = arg[1];
    if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z'))) return 0;
    if (arg[2] != '\0') return 0;
    return (char)(c >= 'a' ? c - 'a' + 'A' : c);
}

/* Case-insensitive wildcard match. Supports * (any chars) and ? (single char). */
static int str_wildcmp(const char *pattern, const char *str) {
    const char *ps = pattern, *ss = str;
    const char *star = NULL, *back = NULL;
    while (*ss) {
        if (*ps == '?' || *ps == *ss) { ps++; ss++; continue; }
        if (*ps == '*') { star = ps++; back = ss; continue; }
        if (star) { ps = star + 1; ss = ++back; continue; }
        return 0;
    }
    while (*ps == '*') ps++;
    return *ps == '\0';
}

/* Check if arg is a range of the form #X-Y or #X-Y where X,Y are tags or
 * indices.  Returns 1 if it is a range, 0 otherwise.
 * On success, *out_start and *out_end are set (1-based for indices, 'A'-'Z' for tags).
 * *out_is_tag is set to 1 for tag ranges (#A-C), 0 for index ranges (#1-3). */
static int parse_range(const char *arg, int *out_start, int *out_end, int *out_is_tag) {
    if (arg == NULL) return 0;
    const char *p = arg;
    if (*p != '#') return 0;
    p++;
    /* Find the dash. */
    const char *dash = strchr(p, '-');
    if (dash == NULL) return 0;
    /* Must end with the end value (no trailing chars). */
    const char *end = dash + 1;
    if (*end == '\0') return 0;

    /* Determine if tag range or index range. */
    int is_tag = 0;
    if ((*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z')) {
        is_tag = 1;
    } else if (*p >= '0' && *p <= '9') {
        is_tag = 0;
    } else {
        return 0;
    }

    /* Validate start and end. */
    if (is_tag) {
        char s = *p;
        char e = *end;
        if ((s >= 'A' && s <= 'Z') || (s >= 'a' && s <= 'z'))
            s = (char)(s >= 'a' ? s - 'a' + 'A' : s);
        if ((e >= 'A' && e <= 'Z') || (e >= 'a' && e <= 'z'))
            e = (char)(e >= 'a' ? e - 'a' + 'A' : e);
        if (s > e) return 0; /* invalid range */
        *out_start = s;
        *out_end = e;
    } else {
        /* Parse numeric start. */
        char *endptr = NULL;
        long start_val = strtol(p, &endptr, 10);
        if (endptr != dash) return 0;
        /* Parse numeric end. */
        long end_val = strtol(end, &endptr, 10);
        if (*endptr != '\0') return 0;
        if (start_val > end_val) return 0;
        *out_start = (int)start_val;
        *out_end = (int)end_val;
    }
    *out_is_tag = is_tag;
    return 1;
}

/* Format a human-readable deletion time for listing. */
char *format_display_time(const FILETIME *ft) {
    SYSTEMTIME st;
    char *out = NULL;
    if (filetime_to_local(ft, &st)) {
        out = (char *)malloc(32);
        if (out != NULL) {
            snprintf(out, 32, "%04d-%02d-%02d %02d:%02d", st.wYear, st.wMonth,
                     st.wDay, st.wHour, st.wMinute);
        }
    }
    return out;
}

/* ------------------------------------------------------------------ */
/* Recycle Bin enumeration.                                           */
/* ------------------------------------------------------------------ */

/* One fully-populated recycle-bin entry. Caller frees. */
typedef struct {
    DWORD index;
    char tag;           /* group tag: 'A', 'B', 'C'… or 0 if unassigned */
    __int64 size;
    FILETIME deleted;
    char *path;   /* original path (owned) */
    IShellItem *pItem; /* IShellItem (owned) */
} rb_item_t;

#ifdef UNDO_INTERACTIVE_MODE
/* Per-item tracking for interactive mode. */
typedef struct {
    int selected;      /* 1 = user has toggled this item */
} interactive_item_t;
#endif

/* Number of items returned by enumerate_recycle_bin(). */
static int g_rb_count = 0;

static int rb_item_cmp_time(const void *a, const void *b) {
    const rb_item_t *ia = (const rb_item_t *)a;
    const rb_item_t *ib = (const rb_item_t *)b;
    if (ia->deleted.dwLowDateTime == ib->deleted.dwLowDateTime &&
        ia->deleted.dwHighDateTime == ib->deleted.dwHighDateTime) {
        return 0;
    }
    /* Newest first: return negative if ia is newer (should come before ib). */
    if (ia->deleted.dwHighDateTime < ib->deleted.dwHighDateTime) return 1;
    if (ia->deleted.dwHighDateTime > ib->deleted.dwHighDateTime) return -1;
    if (ia->deleted.dwLowDateTime < ib->deleted.dwLowDateTime) return 1;
    if (ia->deleted.dwLowDateTime > ib->deleted.dwLowDateTime) return -1;
    return 0;
}

static int rb_item_cmp_size(const void *a, const void *b) {
    const rb_item_t *ia = (const rb_item_t *)a;
    const rb_item_t *ib = (const rb_item_t *)b;
    if (ia->size == ib->size) {
        return 0;
    }
    return ia->size > ib->size ? 1 : -1;
}

static int rb_item_cmp_name(const void *a, const void *b) {
    const rb_item_t *ia = (const rb_item_t *)a;
    const rb_item_t *ib = (const rb_item_t *)b;
    return strcmp(ia->path, ib->path);
}

/* Extract the base directory from a path (everything up to the last '\\'). */
static void get_base_dir(const char *path, char *buf, size_t len) {
    const char *slash = strrchr(path, '\\');
    if (slash) {
        size_t n = (size_t)(slash - path);
        if (n >= len) n = len - 1;
        memcpy(buf, path, n);
        buf[n] = '\0';
    } else {
        snprintf(buf, len, ".");
    }
}

/* Linked-list node for a group (array of indices into items[]). */
typedef struct rb_group_node {
    int *indices;
    int count;
    int indices_cap;
    struct rb_group_node *next;
} rb_group_node_t;

/* Compute the time key string for an item at the given index. */
static void get_time_key(const rb_item_t *item, const char *granularity, char *buf, size_t len) {
    SYSTEMTIME st;
    if (!filetime_to_local(&item->deleted, &st)) {
        snprintf(buf, len, "0000-00-00T00");
        return;
    }
    if (strcmp(granularity, "day") == 0) {
        snprintf(buf, len, "%04d-%02d-%02d", st.wYear, st.wMonth, st.wDay);
    } else if (strcmp(granularity, "minute") == 0) {
        snprintf(buf, len, "%04d-%02d-%02dT%02d:%02d",
                 st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute);
    } else {
        snprintf(buf, len, "%04d-%02d-%02dT%02d",
                 st.wYear, st.wMonth, st.wDay, st.wHour);
    }
}

/* Assign group tags to sorted items.
 *
 * Strategy:
 * 1. Walk the time-sorted items (newest first) sequentially.
 * 2. Items with the same time key AND same base directory form a group.
 * 3. Identical paths are not allowed within a single group — if a path
 *    was already placed in the current group, the item starts a new group.
 * 4. Every item is placed into exactly one group; no items are dropped.
 * 5. Groups are tagged A-Z (max 26). Items beyond 26 groups stay untagged.
 * 6. Items are re-indexed sequentially after flattening. */
static void assign_tags(rb_item_t *items, int count, const char *granularity) {
    if (count == 0) return;

    /* Group linked list: each node is one group. */
    rb_group_node_t *group_head = NULL, *group_tail = NULL;

    for (int i = 0; i < count; i++) {
        /* Compute time key and base directory for this item. */
        char time_key[32];
        get_time_key(&items[i], granularity, time_key, sizeof(time_key));
        char ibase[MAX_PATH];
        get_base_dir(items[i].path, ibase, sizeof(ibase));

        /* Try to add to the current group. */
        if (group_tail && group_tail->count > 0) {
            char gbase[MAX_PATH];
            get_base_dir(items[group_tail->indices[0]].path, gbase, sizeof(gbase));
            char gtime[32];
            get_time_key(&items[group_tail->indices[0]], granularity, gtime, sizeof(gtime));

            if (strcmp(gtime, time_key) == 0 && strcmp(gbase, ibase) == 0) {
                /* Same group — check for duplicate path within this group. */
                int dup = 0;
                for (int k = 0; k < group_tail->count; k++) {
                    if (strcmp(items[group_tail->indices[k]].path, items[i].path) == 0) {
                        dup = 1;
                        break;
                    }
                }
                if (!dup) {
                    /* Dynamic growth for group indices (fix 5.4). */
                    int grow_failed = 0;
                    if (group_tail->count >= group_tail->indices_cap) {
                        int *new_indices = (int *)realloc(group_tail->indices,
                                          sizeof(int) * (size_t)group_tail->indices_cap * 2);
                        if (new_indices == NULL) {
                            /* Cannot grow this group. Leave it intact (realloc
                             * does not free the original block on failure) and
                             * give item i its own group below instead of
                             * dropping it — every item must land in exactly
                             * one group. */
                            grow_failed = 1;
                        } else {
                            group_tail->indices = new_indices;
                            group_tail->indices_cap *= 2;
                        }
                    }
                    if (!grow_failed) {
                        group_tail->indices[group_tail->count++] = i;
                        continue;
                    }
                    /* grow_failed: fall through to start a new group. */
                }
            }
        }

        /* Start a new group (either first item, different time, different base dir,
         * or duplicate path within the current group). */
        rb_group_node_t *grp = (rb_group_node_t *)malloc(sizeof(rb_group_node_t));
        if (grp == NULL) {
            goto bail;
        }
        int *grp_indices = (int *)malloc(sizeof(int) * 4);
        if (grp_indices == NULL) {
            free(grp);
            goto bail;
        }
        grp->indices_cap = 4;
        grp->indices = grp_indices;
        grp->count = 0;
        grp->next = NULL;
        if (group_tail)
            group_tail->next = grp;
        else
            group_head = grp;
        group_tail = grp;

        grp->indices[grp->count++] = i;
    }

    /* Tag every item in each group (max 26 groups, A-Z). */
    int group_count = 0;
    for (rb_group_node_t *g = group_head; g; g = g->next) {
        if (group_count < 26) {
            for (int k = 0; k < g->count; k++) {
                items[g->indices[k]].tag = (char)('A' + group_count);
            }
        }
        group_count++;
    }

    /* Flatten groups back into the items array using a temp buffer to avoid
     * in-place overlap corruption, then re-index. */
    rb_item_t *flat = (rb_item_t *)malloc((size_t)count * sizeof(rb_item_t));
    if (flat != NULL) {
        int dst = 0;
        for (rb_group_node_t *g = group_head; g; g = g->next) {
            for (int k = 0; k < g->count; k++) {
                flat[dst] = items[g->indices[k]];
                flat[dst].index = (DWORD)dst;
                dst++;
            }
        }
        /* Copy back all items (every item was placed in a group). */
        memcpy(items, flat, (size_t)count * sizeof(rb_item_t));
        free(flat);
    }
    /* If the temp buffer allocation failed, skip the reorder/re-index: items
     * keep their tags and current order. Callers re-sort by time and reassign
     * sequential indices afterwards, so this degrades safely. */

bail:
    /* Free all temporary structures. The OOM bail-out path above reaches
     * this without having tagged or flattened, leaving items untouched. */
    {
        rb_group_node_t *g = group_head;
        while (g) {
            rb_group_node_t *next = g->next;
            free(g->indices);
            free(g);
            g = next;
        }
    }
    return;
}

/* ------------------------------------------------------------------ */
/* Enumerate items from a single Recycle Bin directory.               */
/* ------------------------------------------------------------------ */

/* Append items found in one SID directory to the items array. */
static void enumerate_sid_dir(const wchar_t *sid_dir,
                              rb_item_t **items, int *count,
                              int *items_cap)
{
    /* Enumerate files inside this SID directory. */
    wchar_t file_search[MAX_PATH];
    if (swprintf_s(file_search, MAX_PATH, L"%s\\*", sid_dir) < 0) {
        return;
    }

    WIN32_FIND_DATAW file_find;
    HANDLE hFileFind = FindFirstFileW(file_search, &file_find);
    if (hFileFind == INVALID_HANDLE_VALUE) {
        return;
    }

    do {
        if (wcscmp(file_find.cFileName, L".") == 0 || wcscmp(file_find.cFileName, L"..") == 0) {
            continue;
        }

        /* The metadata file is named like $IXXXXXXXX (not $R which is the data file). */
        if (file_find.cFileName[0] != L'$' || file_find.cFileName[1] != L'I') {
            continue;
        }

        /* Check for corresponding $R data file - skip orphaned $I files.
         * The $I and $R files share the same random string but have different prefixes.
         * e.g. $IPAELG4.o -> $RPAELG4.o (not $RIPAELG4.o)
         */
        wchar_t r_path[MAX_PATH];
        if (swprintf_s(r_path, MAX_PATH, L"%s\\", sid_dir) < 0) {
            continue;
        }
        /* Build $R filename: replace $I prefix with $R, keeping the rest. */
        if (file_find.cFileName[0] != L'$' || file_find.cFileName[1] != L'I') {
            continue;
        }
        /* Copy everything after '$I' and prepend '$R'. */
        if (swprintf_s(r_path + wcslen(r_path), MAX_PATH - (DWORD)wcslen(r_path),
                       L"$R%ls", file_find.cFileName + 2) < 0) {
            continue;
        }
        DWORD attr = GetFileAttributesW(r_path);
        if (attr == INVALID_FILE_ATTRIBUTES) {
            /* No corresponding $R file, skip this orphaned $I file. */
            continue;
        }

        /* Get the original file path from the $I file. */
        wchar_t i_path[MAX_PATH];
        if (swprintf_s(i_path, MAX_PATH, L"%s\\%s", sid_dir, file_find.cFileName) < 0) {
            continue;
        }

        /* Read the original path from the $I file. */
        HANDLE hFile = CreateFileW(i_path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
        if (hFile != INVALID_HANDLE_VALUE) {
            LARGE_INTEGER file_size_li;
            if (GetFileSizeEx(hFile, &file_size_li) && file_size_li.QuadPart > 28) {
                /* fix 5.2: reject suspiciously large $I files (>64 MB). */
                if (file_size_li.QuadPart > 64 * 1024 * 1024) {
                    CloseHandle(hFile);
                    continue;
                }

                /*
                 * $I file format:
                 *   Bytes 0-3:  Unknown (usually 0x00000002)
                 *   Bytes 4-7:  Unknown (usually 0)
                 *   Bytes 8-15: FILETIME (deletion time)
                 *   Bytes 16-23: FILETIME (last write time)
                 *   Bytes 24-27: Original path length in characters (DWORD, LE)
                 *   Bytes 28+:   Original path in UTF-16LE
                 *   After path:  Original file size (LARGE_INTEGER, 8 bytes)
                 */
                /* Read entire file into memory. */
                size_t buf_size = (size_t)file_size_li.QuadPart;
                UCHAR *buf = (UCHAR *)malloc(buf_size);
                DWORD bytes_read = 0;
                if (buf && ReadFile(hFile, buf, (DWORD)file_size_li.QuadPart, &bytes_read, NULL) && bytes_read >= 28) {
                    /* Read path length from offset 24 (in characters). */
                    DWORD path_len_chars = buf[24] | (buf[25] << 8) | (buf[26] << 16) | (buf[27] << 24);
                    DWORD path_bytes = path_len_chars * sizeof(WCHAR);

                    if (path_bytes > 0 && 28 + path_bytes <= (DWORD)file_size_li.QuadPart) {
                        /* Read the path (UTF-16LE) from offset 28. */
                        WCHAR *original_path_w = (WCHAR *)(buf + 28);

                        /* Convert to UTF-8 using the known character count
                         * (no null-terminator write needed — avoids overflow). */
                        int utf8_len = WideCharToMultiByte(CP_UTF8, 0, original_path_w,
                                                           path_len_chars, NULL, 0, NULL, NULL);
                        if (utf8_len > 0) {
                            char *utf8_path = (char *)malloc(utf8_len + 1);
                            if (utf8_path) {
                                WideCharToMultiByte(CP_UTF8, 0, original_path_w,
                                                    path_len_chars, utf8_path, utf8_len, NULL, NULL);
                                utf8_path[utf8_len] = '\0';

                                /* Try to get original file size from the $I file (after the path). */
                                __int64 orig_size = 0;
                                if (28 + path_bytes + 8 <= (DWORD)file_size_li.QuadPart) {
                                    UCHAR *sp = buf + 28 + path_bytes;
                                    orig_size = (unsigned __int64)sp[0] |
                                                ((unsigned __int64)sp[1] << 8) |
                                                ((unsigned __int64)sp[2] << 16) |
                                                ((unsigned __int64)sp[3] << 24) |
                                                ((unsigned __int64)sp[4] << 32) |
                                                ((unsigned __int64)sp[5] << 40) |
                                                ((unsigned __int64)sp[6] << 48) |
                                                ((unsigned __int64)sp[7] << 56);
                                }

                                /* If $I file doesn't have valid size, try reading from $R data file. */
                                if (orig_size == 0) {
                                    wchar_t r_path2[MAX_PATH];
                                    if (swprintf_s(r_path2, MAX_PATH, L"%s\\$R%ls", sid_dir, file_find.cFileName + 2) >= 0) {
                                        HANDLE hRFile = CreateFileW(r_path2, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
                                        if (hRFile != INVALID_HANDLE_VALUE) {
                                            LARGE_INTEGER r_size;
                                            if (GetFileSizeEx(hRFile, &r_size) && r_size.QuadPart > 0) {
                                                orig_size = r_size.QuadPart;
                                            }
                                            CloseHandle(hRFile);
                                        }
                                    }
                                }

                                /* Get deletion time from the $I file's last write time. */
                                FILETIME local_ft;
                                FileTimeToLocalFileTime(&file_find.ftLastWriteTime, &local_ft);

                                /* Dynamic growth for items array (fix 5.3: exponential growth). */
                                if (*count >= *items_cap) {
                                    *items_cap = (*items_cap == 0) ? 16 : *items_cap * 2;
                                    rb_item_t *new_items = (rb_item_t *)realloc(*items,
                                        sizeof(rb_item_t) * (size_t)*items_cap);
                                    if (new_items) {
                                        *items = new_items;
                                    } else {
                                        free(utf8_path);
                                        continue;
                                    }
                                }

                                (*items)[*count].path = utf8_path;
                                (*items)[*count].size = orig_size;
                                (*items)[*count].deleted = local_ft;
                                (*items)[*count].tag = 0;

                                /* fix 4.1: create IShellItem for the $R data file so restore works. */
                                (*items)[*count].pItem = NULL;
                                {
                                    wchar_t r_full[MAX_PATH];
                                    if (swprintf_s(r_full, MAX_PATH, L"%s\\$R%ls",
                                                   sid_dir, file_find.cFileName + 2) >= 0) {
                                        HRESULT hr = SHCreateItemFromParsingName(r_full, NULL,
                                            &IID_IShellItem, (void **)&(*items)[*count].pItem);
                                        if (FAILED(hr)) {
                                            (*items)[*count].pItem = NULL;
                                        }
                                    }
                                }
                                (*count)++;
                            }
                        }
                    }
                }
                free(buf);
            }
            CloseHandle(hFile);
        }
    } while (FindNextFileW(hFileFind, &file_find));
    FindClose(hFileFind);
}

/* Enumerate all recycle-bin items from all logical drives. */
static rb_item_t *enumerate_recycle_bin(void) {
    /*
     * Use SHGetKnownFolderPath to get the Recycle Bin directory, then enumerate
     * files on disk. This is more reliable than IShellFolder::EnumObjects for
     * the Recycle Bin namespace extension.
     */
    /*
     * The per-user Recycle Bin is at <system drive>:\$Recycle.Bin\<SID>\.
     * We enumerate the $Recycle.Bin directory to find SID subdirectories,
     * then enumerate files inside each.
     */
    /* fix 1.1: enumerate all drives instead of hardcoding C: */
    DWORD drives = GetLogicalDrives();
    rb_item_t *items = NULL;
    int count = 0;
    int items_cap = 0;

    /* Get current user's SID to only enumerate their recycle bin. */
    wchar_t user_name[MAX_PATH];
    DWORD user_name_len = MAX_PATH;
    if (!GetUserNameW(user_name, &user_name_len)) {
        fprintf(stderr, "undo: GetUserNameW failed: 0x%08lx\n", (unsigned long)GetLastError());
        return NULL;
    }

    DWORD sid_size = 0, domain_len = 0;
    SID_NAME_USE use;
    wchar_t domain[MAX_PATH];
    /* First call to get required buffer sizes. */
    LookupAccountNameW(NULL, user_name, NULL, &sid_size, domain, &domain_len, &use);

    if (sid_size == 0 || sid_size > MAX_SID_SIZE || domain_len == 0 || domain_len > MAX_PATH) {
        fprintf(stderr, "undo: LookupAccountNameW size check failed\n");
        return NULL;
    }

    UCHAR *sid_buf = (UCHAR *)LocalAlloc(LPTR, sid_size);
    if (!sid_buf) {
        fprintf(stderr, "undo: LocalAlloc failed\n");
        return NULL;
    }

    if (!LookupAccountNameW(NULL, user_name, (PSID)sid_buf, &sid_size, domain, &domain_len, &use)) {
        fprintf(stderr, "undo: LookupAccountNameW failed: 0x%08lx\n", (unsigned long)GetLastError());
        LocalFree(sid_buf);
        return NULL;
    }

    /* Convert SID to string for comparison with directory names. */
    LPWSTR user_sid_str = NULL;
    if (!ConvertSidToStringSidW((PSID)sid_buf, &user_sid_str)) {
        fprintf(stderr, "undo: ConvertSidToStringSidW failed: 0x%08lx\n", (unsigned long)GetLastError());
        LocalFree(sid_buf);
        return NULL;
    }

    /* Iterate over all logical drives. */
    for (int drive = 0; drive < 26; drive++) {
        if (!(drives & (1u << drive))) {
            continue;
        }

        wchar_t recycle_bin_base[MAX_PATH];
        wchar_t drive_letter = (wchar_t)('A' + drive);
        if (swprintf_s(recycle_bin_base, MAX_PATH, L"%c:\\$Recycle.Bin", drive_letter) < 0) {
            continue;
        }

        wchar_t sid_search[MAX_PATH];
        if (swprintf_s(sid_search, MAX_PATH, L"%s\\*", recycle_bin_base) < 0) {
            continue;
        }

        WIN32_FIND_DATAW sid_find;
        HANDLE hSidFind = FindFirstFileW(sid_search, &sid_find);
        if (hSidFind == INVALID_HANDLE_VALUE) {
            continue;
        }

        do {
            if (wcscmp(sid_find.cFileName, L".") == 0 || wcscmp(sid_find.cFileName, L"..") == 0) {
                continue;
            }

            /* Only process the current user's SID directory. */
            if (wcscmp(sid_find.cFileName, user_sid_str) != 0) {
                continue;
            }

            /* Build path to SID directory. */
            wchar_t sid_dir[MAX_PATH];
            if (swprintf_s(sid_dir, MAX_PATH, L"%s\\%s", recycle_bin_base, sid_find.cFileName) < 0) {
                continue;
            }

            /* Enumerate items in this SID directory. */
            enumerate_sid_dir(sid_dir, &items, &count, &items_cap);
        } while (FindNextFileW(hSidFind, &sid_find));

        FindClose(hSidFind);
    }

    /* Cleanup SID resources. */
    LocalFree(user_sid_str);
    LocalFree(sid_buf);

    if (items) {
        g_rb_count = count;
        qsort(items, (size_t)count, sizeof(rb_item_t), rb_item_cmp_time);
        /* Assign sequential indices after sorting (newest first). */
        for (int i = 0; i < count; i++) {
            items[i].index = (DWORD)i;
        }
        /* Tags are assigned in main() after granularity is known. */
    } else if (count == 0) {
        /* Empty Recycle Bin — return a valid empty array, not NULL. */
        items = (rb_item_t *)calloc(1, sizeof(rb_item_t));
        if (items) {
            g_rb_count = 0;
        }
    }
    return items;
}

/* ------------------------------------------------------------------ */
/* Matching / selection.                                              */
/* ------------------------------------------------------------------ */

/* Case-insensitive comparison of two NUL-terminated strings. */
static int str_icmp(const char *a, const char *b) {
    while (*a && *b) {
        int ca = (unsigned char)*a;
        int cb = (unsigned char)*b;
        if (ca >= 'A' && ca <= 'Z') ca += 32;
        if (cb >= 'A' && cb <= 'Z') cb += 32;
        if (ca != cb) {
            return ca < cb ? -1 : 1;
        }
        a++;
        b++;
    }
    return (unsigned char)*a - (unsigned char)*b;
}

/* Match an argument against the recycle-bin entry's original path. */
static int rb_item_matches_path(const rb_item_t *item, const char *arg) {
    /* Exact (case-insensitive) full-path match first. */
    if (str_icmp(item->path, arg) == 0) {
        return 1;
    }
    /* Fall back to basename match. */
    const char *slash = strrchr(item->path, '\\');
    const char *name;
    if (slash != NULL) {
        name = slash + 1;
    } else {
        name = item->path;
    }

    const char *arg_slash = strrchr(arg, '\\');
    const char *arg_name;
    if (arg_slash != NULL) {
        arg_name = arg_slash + 1;
    } else {
        arg_name = arg;
    }

    return str_icmp(name, arg_name) == 0;
}

/* Parse a numeric index argument. Returns 1 if it is # followed by digits. */
static int parse_index(const char *arg, DWORD *out_index) {
    if (arg == NULL || arg[0] != '#') return 0;
    const char *p = arg + 1;
    if (*p < '0' || *p > '9') return 0;
    for (const char *q = p; *q; q++) {
        if (*q < '0' || *q > '9') {
            return 0;
        }
    }
    /* fix 1.6: reject overflow (10 digits fits in DWORD; 11+ might overflow). */
    size_t len = (size_t)(p - arg);
    if (len > 11) {
        return 0;
    }
    *out_index = (DWORD)strtoul(p, NULL, 10);
    return 1;
}

/* Get terminal screen buffer info. Returns 0 on success. */
static int get_console_size(COORD *size, COORD *cursor) {
    HANDLE hOut = GetStdHandle(STD_OUTPUT_HANDLE);
    if (hOut == INVALID_HANDLE_VALUE) return -1;
    CONSOLE_SCREEN_BUFFER_INFO csbi;
    if (!GetConsoleScreenBufferInfo(hOut, &csbi)) return -1;
    if (size) size->X = csbi.srWindow.Right - csbi.srWindow.Left + 1;
    if (size) size->Y = csbi.srWindow.Bottom - csbi.srWindow.Top + 1;
    if (cursor) cursor->X = csbi.dwCursorPosition.X;
    if (cursor) cursor->Y = csbi.dwCursorPosition.Y;
    return 0;
}

/* Truncate a long path to fit within 'avail' characters (including prefix).
 * Treats the path as a single string and truncates from the MIDDLE,
 * showing both the start and the end.
 */
static void truncate_path(const char *path, char *buf, size_t buf_len,
                          int avail, int prefix_len) {
    if (path == NULL) {
        /* Do not pass a NULL pointer to %s (undefined behavior). */
        snprintf(buf, buf_len, "(null)");
        return;
    }

    int available = avail - prefix_len;
    if (available < 10) available = 10;

    size_t path_len = strlen(path);
    if (path_len <= (size_t)available) {
        snprintf(buf, buf_len, "%s", path);
        return;
    }

    /* Reserve 1 column for the ellipsis character (U+2026 is 1 column wide). */
    size_t keep = (size_t)available - 1;
    if (keep < 4) keep = 4;

    size_t half = keep / 2;
    size_t tail = keep - half;

    snprintf(buf, buf_len, "%.*s\u2026%.*s",
             (int)half, path, (int)tail, path + path_len - tail);
}

#ifdef UNDO_INTERACTIVE_MODE

/* ------------------------------------------------------------------ */
/* Interactive selection mode.                                        */
/* ------------------------------------------------------------------ */

/* Forward declarations for functions defined later in this file. */
static void print_file_entry(const rb_item_t *item, const int *tag_counts,
                             const char *prefix, int show_grp, int aligned,
                             int trailing_nl);
static int restore_item_by_shell_item(IShellItem *pItem, const char *path);

/* Append formatted text to the render buffer without overflowing.
 * Unlike a raw `off += snprintf(buf + off, buf_cap - off, ...)`, the
 * reported length is clamped, so `off` can never pass `buf_cap` when a
 * line does not fit (a truncated frame beats heap corruption: the old
 * pattern let `buf_cap - off` underflow to a huge size_t).
 * Returns the new offset. */
static size_t tui_append(char *buf, size_t buf_cap, size_t off,
                         const char *fmt, ...) {
    if (off >= buf_cap) {
        return buf_cap;
    }
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf + off, buf_cap - off, fmt, ap);
    va_end(ap);
    if (n < 0) {
        return off;
    }
    if ((size_t)n >= buf_cap - off) {
        /* Truncated: mark the buffer full (vsnprintf already NUL-terminated
         * at buf[buf_cap - 1]); later appends become no-ops. */
        return buf_cap - 1;
    }
    return off + (size_t)n;
}

/* Calculate viewport start index to keep selector visible. */
static int calc_viewport(int selector, int viewport_rows, int total_items, int *out_start) {
    if (total_items <= viewport_rows) {
        *out_start = 0;
        return total_items;
    }
    /* Keep viewport start fixed while selector stays inside. */
    if (selector >= *out_start && selector < *out_start + viewport_rows) {
        return viewport_rows;
    }
    /* Selector is outside — recenter. */
    int start = selector - viewport_rows / 2;
    if (start < 0) start = 0;
    if (start + viewport_rows > total_items) {
        start = total_items - viewport_rows;
    }
    *out_start = start;
    return viewport_rows;
}

/* ------------------------------------------------------------------ */
/* Interactive mode cleanup.                                          */
/* ------------------------------------------------------------------ */

/* Reset terminal state: show cursor, reset ANSI, restore screen.
 * is_inline — 1 if rendering inline (skip alternate screen exit). */
static void interactive_cleanup(int is_inline) {
    if (!is_inline) {
        printf(ANSI_NORMAL_SCREEN);
    }
    printf(ANSI_CURSOR_SHOW ANSI_RESET_ALL);
    fflush(stdout);
}


/* Render one full frame into a buffer and write it in one shot. */
static void render_frame(const rb_item_t *items, int count,
                         interactive_item_t *state,
                         int selector, int selected_count,
                         int viewport_rows, int *start) {
    /* Calculate viewport. */
    calc_viewport(selector, viewport_rows, count, start);
    int visible = count - *start;
    if (visible > viewport_rows) visible = viewport_rows;

    /* Allocate output buffer — 256 bytes per line is plenty. */
    size_t buf_cap = (size_t)(viewport_rows + 6) * 256;
    char *buf = (char *)malloc(buf_cap);
    if (!buf) return;
    size_t off = 0;

    /* Clear screen and move to home. */
    off = tui_append(buf, buf_cap, off, "\x1b[2J\x1b[H");

    /* Header. */
    off = tui_append(buf, buf_cap, off, "Interactive Restore — %d items\n", count);
    off = tui_append(buf, buf_cap, off, "%s───────────────────────────────────────────────────────────────────────%s\n",
        ANSI_BOLD, ANSI_RESET);

    /* Terminal width for path truncation — query once per frame, not per row. */
    COORD scr_size = {0};
    int avail_width = 80;
    if (get_console_size(&scr_size, NULL) == 0) {
        avail_width = (int)scr_size.X;
    }

    /* Render visible items. */
    for (int i = 0; i < visible; i++) {
        int idx = *start + i;
        const char *bg = NULL;
        if ((int)idx == selector) {
            bg = SCHEME_SELECTOR_BG;
        } else if (state[idx].selected) {
            bg = SCHEME_SELECTED_BG;
        }
        if (bg) off = tui_append(buf, buf_cap, off, "%s", bg);

        char *size_str = human_size(items[idx].size);
        char *disp_time = format_display_time(&items[idx].deleted);
        /* Selector line uses its own scheme — no tag color, no bold. */
        int is_selector = (idx == selector);
        const char *tag_color = (!is_selector && color_enabled() && items[idx].tag)
                                    ? group_color(items[idx].tag) : NULL;

        if (tag_color) off = tui_append(buf, buf_cap, off, "%s", tag_color);

        /* Index — bold when color enabled (not on selector line). */
        if (color_enabled() && !is_selector) {
            off = tui_append(buf, buf_cap, off, ANSI_BOLD "#%-3d" ANSI_BOLD_OFF,
                (int)(items[idx].index + 1));
        } else {
            off = tui_append(buf, buf_cap, off, "#%-3d", (int)(items[idx].index + 1));
        }
        /* Fixed-width columns: size %10s, time %-19s. Colorize when item has tag. */
        if (color_enabled() && items[idx].tag && tag_color) {
            off = tui_append(buf, buf_cap, off, " %s%10s    %s%-19s",
                tag_color, size_str ? size_str : "N/A",
                tag_color, disp_time ? disp_time : "N/A");
        } else {
            off = tui_append(buf, buf_cap, off, " %10s    %-19s",
                size_str ? size_str : "N/A",
                disp_time ? disp_time : "N/A");
        }

        /* Tag column — pad to fixed width for alignment. */
        if (items[idx].tag) {
            if (color_enabled() && tag_color) {
                off = tui_append(buf, buf_cap, off, " " ANSI_BOLD "%s#%c" ANSI_BOLD_OFF,
                    tag_color, items[idx].tag);
            } else {
                off = tui_append(buf, buf_cap, off, " #%c", items[idx].tag);
            }
        } else {
            off = tui_append(buf, buf_cap, off, "   ");
        }

        /* Path — colorized when item has a tag; always reset before newline.
         * Truncated to fit the terminal width (queried once per frame). */
        int prefix_chars = 4 + 34 + 4 + 3; /* index + size+time + tag + path prefix */
        char path_buf[1024];
        truncate_path(items[idx].path, path_buf, sizeof(path_buf),
                      avail_width, prefix_chars);

        if (color_enabled() && items[idx].tag && tag_color) {
            off = tui_append(buf, buf_cap, off, "   %s%s", tag_color, path_buf);
            off = tui_append(buf, buf_cap, off, ANSI_RESET);
        } else {
            off = tui_append(buf, buf_cap, off, "   %s", path_buf);
            off = tui_append(buf, buf_cap, off, ANSI_RESET);
        }
        off = tui_append(buf, buf_cap, off, "\n");
        free(size_str);
        free(disp_time);
    }

    /* Fill remaining viewport rows with blank lines. */
    for (int i = visible; i < viewport_rows; i++) {
        off = tui_append(buf, buf_cap, off, "\n");
    }

    /* Footer separator + help line. */
    off = tui_append(buf, buf_cap, off, "%s───────────────────────────────────────────────────────────────────────%s\n",
        ANSI_BOLD, ANSI_RESET);
    off = tui_append(buf, buf_cap, off, "  %s↑↓/j/k%s move  %sspace%s toggle  %sShift+Space%s toggle group  %senter%s restore  %sescape%s cancel  %sctrl+c%s quit\n",
        ANSI_BOLD, ANSI_RESET,
        ANSI_BOLD, ANSI_RESET,
        ANSI_BOLD, ANSI_RESET,
        ANSI_BOLD, ANSI_RESET,
        ANSI_BOLD, ANSI_RESET,
        ANSI_BOLD, ANSI_RESET);
    off = tui_append(buf, buf_cap, off, "  Selected: %d/%d\r", selected_count, count);

    /* Write everything in one go. */
    fwrite(buf, 1, off, stdout);
    fflush(stdout);
    free(buf);
}

/* Render one frame inline (no full-screen clear, same colors as alt-screen).
 * Returns the number of rows rendered. */
static int render_inline_frame(const rb_item_t *items, int count,
                               interactive_item_t *state,
                               int selector, int selected_count,
                               int viewport_rows, int *start) {
    /* Calculate viewport. */
    calc_viewport(selector, viewport_rows, count, start);
    int visible = count - *start;
    if (visible > viewport_rows) visible = viewport_rows;

    /* Total rows the frame occupies on screen: title(1) + separator(1) +
     * items(visible) + separator(1) + help(1) + the final "Selected:" row,
     * which has no trailing newline but still occupies a row. */
    int total_rows = visible + 5;

    /* Allocate output buffer — 256 bytes per line is plenty. */
    size_t buf_cap = (size_t)(visible + 6) * 256;
    char *buf = (char *)malloc(buf_cap);
    if (!buf) return 0;
    size_t off = 0;

    /* No \x1b[2J\x1b[H — caller handles cursor positioning and clearing. */

    /* Header. */
    off = tui_append(buf, buf_cap, off, "Interactive Restore — %d items\n", count);
    off = tui_append(buf, buf_cap, off, "%s───────────────────────────────────────────────────────────────────────%s\n",
        ANSI_BOLD, ANSI_RESET);

    /* Terminal width for path truncation — query once per frame, not per row. */
    COORD scr_size = {0};
    int avail_width = 80;
    if (get_console_size(&scr_size, NULL) == 0) {
        avail_width = (int)scr_size.X;
    }

    /* Render visible items — same background color logic as render_frame(). */
    for (int i = 0; i < visible; i++) {
        int idx = *start + i;
        const char *bg = NULL;
        if ((int)idx == selector) {
            bg = SCHEME_SELECTOR_BG;
        } else if (state[idx].selected) {
            bg = SCHEME_SELECTED_BG;
        }
        if (bg) off = tui_append(buf, buf_cap, off, "%s", bg);

        char *size_str = human_size(items[idx].size);
        char *disp_time = format_display_time(&items[idx].deleted);
        /* Selector line uses its own scheme — no tag color, no bold. */
        int is_selector = (idx == selector);
        const char *tag_color = (!is_selector && color_enabled() && items[idx].tag)
                                    ? group_color(items[idx].tag) : NULL;

        if (tag_color) off = tui_append(buf, buf_cap, off, "%s", tag_color);

        /* Index — bold when color enabled (not on selector line). */
        if (color_enabled() && !is_selector) {
            off = tui_append(buf, buf_cap, off, ANSI_BOLD "#%-3d" ANSI_BOLD_OFF,
                (int)(items[idx].index + 1));
        } else {
            off = tui_append(buf, buf_cap, off, "#%-3d", (int)(items[idx].index + 1));
        }
        /* Fixed-width columns: size %10s, time %-19s. Colorize when item has tag. */
        if (color_enabled() && items[idx].tag && tag_color) {
            off = tui_append(buf, buf_cap, off, " %s%10s    %s%-19s",
                tag_color, size_str ? size_str : "N/A",
                tag_color, disp_time ? disp_time : "N/A");
        } else {
            off = tui_append(buf, buf_cap, off, " %10s    %-19s",
                size_str ? size_str : "N/A",
                disp_time ? disp_time : "N/A");
        }

        /* Tag column — pad to fixed width for alignment. */
        if (items[idx].tag) {
            if (color_enabled() && tag_color) {
                off = tui_append(buf, buf_cap, off, " " ANSI_BOLD "%s#%c" ANSI_BOLD_OFF,
                    tag_color, items[idx].tag);
            } else {
                off = tui_append(buf, buf_cap, off, " #%c", items[idx].tag);
            }
        } else {
            off = tui_append(buf, buf_cap, off, "   ");
        }

        /* Path — colorized when item has a tag; always reset before newline.
         * Truncated to fit the terminal width (queried once per frame). */
        int prefix_chars = 4 + 34 + 4 + 3;
        char path_buf[1024];
        truncate_path(items[idx].path, path_buf, sizeof(path_buf),
                      avail_width, prefix_chars);

        if (color_enabled() && items[idx].tag && tag_color) {
            off = tui_append(buf, buf_cap, off, "   %s%s", tag_color, path_buf);
            off = tui_append(buf, buf_cap, off, ANSI_RESET);
        } else {
            off = tui_append(buf, buf_cap, off, "   %s", path_buf);
            off = tui_append(buf, buf_cap, off, ANSI_RESET);
        }
        off = tui_append(buf, buf_cap, off, "\n");
        free(size_str);
        free(disp_time);
    }

    /* Footer separator + help line. */
    off = tui_append(buf, buf_cap, off, "%s───────────────────────────────────────────────────────────────────────%s\n",
        ANSI_BOLD, ANSI_RESET);
    off = tui_append(buf, buf_cap, off, "  %s↑↓/j/k%s move  %sspace%s toggle  %sShift+Space%s toggle group  %senter%s restore  %sescape%s cancel  %sctrl+c%s quit\n",
        ANSI_BOLD, ANSI_RESET,
        ANSI_BOLD, ANSI_RESET,
        ANSI_BOLD, ANSI_RESET,
        ANSI_BOLD, ANSI_RESET,
        ANSI_BOLD, ANSI_RESET,
        ANSI_BOLD, ANSI_RESET);
    off = tui_append(buf, buf_cap, off, "  Selected: %d/%d\r", selected_count, count);

    /* Write everything in one go. */
    fwrite(buf, 1, off, stdout);
    fflush(stdout);
    free(buf);

    return total_rows;
}

/* Interactive single-item selector for multiple matches.
 * Returns the selected index in items[], or -1 if cancelled. */
static int interactive_select_match(rb_item_t *items, int count,
                                    const int *tag_counts) {
    int selector = 0;
    int cancelled = 0;

    /* If the full frame exceeds the available height from the cursor
     * position, pre-scroll the buffer so the saved cursor position
     * lands inside the visible window.
     *
     * Save cursor at entry, emit frame_height newlines to reserve buffer
     * space, restore back to entry, save again.  The second save is now
     * at the correct adjusted position — frame_height lines above the
     * original entry point, which is where the TUI will render. */
    COORD screen_size = { 80, 25 };
    COORD cursor_pos = { 0, 0 };
    if (get_console_size(&screen_size, &cursor_pos) != 0) {
        fprintf(stderr, "undo: cannot detect terminal size, falling back to default.\n");
        screen_size.Y = 25;
    }
    int avail = (int)screen_size.Y - (int)cursor_pos.Y;

    /* Page through long match lists: render at most `vrows` items per frame
     * (one row is reserved for the header). */
    int vrows = avail - 1;
    if (vrows < 1) vrows = 1;
    if (vrows > count) vrows = count;
    int frame_height = 1 + vrows;  /* header + visible items */

    printf(ANSI_CURSOR_SAVE);          /* 1. store original cursor */

    if (frame_height > avail) {
        for (int i = 0; i < frame_height; i++) {
            putchar('\n');                  /* 2. emit frame_height eols */
        }

        printf(ANSI_CURSOR_RESTORE);       /* 3. restore to original */

        int diff = (frame_height - avail) + 1;
        printf("\x1b[%dA", diff);

        printf(ANSI_CURSOR_SAVE);          /* 4. store adjusted position */
    }
    fflush(stdout);

    /* Hide cursor. */
    printf(ANSI_CURSOR_HIDE);

    while (1) {
        /* Restore cursor to entry point and clear below. */
        printf(ANSI_CURSOR_RESTORE "\x1b[J");

        /* Compute the window of items visible around the selector. */
        int start = 0;
        if (selector < start) {
            start = selector;
        } else if (selector >= start + vrows) {
            start = selector - vrows + 1;
        }
        if (start + vrows > count) start = count - vrows;

        /* Header (shows the visible range when the list is paged). */
        if (count > vrows) {
            printf("Multiple items match. Select one (items %d-%d of %d):\n",
                   start + 1, start + vrows, count);
        } else {
            printf("Multiple items match. Select one:\n");
        }
        for (int i = start; i < start + vrows; i++) {
            const char *bg = NULL;
            if (i == selector) {
                bg = SCHEME_SELECTOR_BG;
            }
            if (bg) printf("%s", bg);

            /* Last visible row: no trailing EOL — one would push the cursor
             * to a fresh line and leave an empty row below the list. */
            print_file_entry(&items[i], tag_counts, NULL, 1, 1,
                             i < start + vrows - 1);

            if (bg) printf(ANSI_RESET);
        }
        printf("\r");

        /* Keep the cursor hidden while the list is up (it is shown again
         * on exit); just flush the frame. */
        fflush(stdout);

        /* Read keypress. */
        int ch = _getch();

        if (ch == 0 || ch == 0xe0) {
            /* Extended key (arrow keys, etc.). */
            int ext = _getch();
            switch (ext) {
                case 0x48:  /* Up arrow */
                    if (selector > 0) selector--;
                    break;
                case 0x4B:  /* Left arrow */
                    if (selector > 0) selector--;
                    break;
                case 0x4D:  /* Right arrow */
                    if (selector < count - 1) selector++;
                    break;
                case 0x50:  /* Down arrow */
                    if (selector < count - 1) selector++;
                    break;
                case 0x47:  /* Home */
                    selector = 0;
                    break;
                case 0x4F:  /* End */
                    selector = count - 1;
                    break;
                case 0x49:  /* PgUp */
                    selector = (selector > vrows) ? selector - vrows : 0;
                    break;
                case 0x51:  /* PgDn */
                    selector = (selector + vrows < count) ? selector + vrows : count - 1;
                    break;
            }
        } else {
            switch (ch) {
                case 'q': case 'Q':
                case 27:  /* Esc */
                case 3:   /* Ctrl+C */
                    cancelled = 1;
                    goto end_loop;
                case '\r': case '\n':  /* Enter */
                    goto end_loop;
                case 'j': case 'J':
                    if (selector < count - 1) selector++;
                    break;
                case 'k': case 'K':
                    if (selector > 0) selector--;
                    break;
                case 'g':
                    selector = 0;
                    break;
                case 'G':
                    selector = count - 1;
                    break;
            }
        }
    }
end_loop:
    /* Show cursor, restore position, clear TUI. */
    printf(ANSI_CURSOR_SHOW ANSI_CURSOR_RESTORE "\x1b[J");
    fflush(stdout);

    return cancelled ? -1 : selector;
}

/* Select or deselect all items in the same group (tag) as the item at 'selector'.
 * Toggles: if all items in the group are already selected, deselect them all.
 * Returns the new selected_count. */
static int toggle_group_selection(rb_item_t *items, interactive_item_t *state,
                                   int count, int selector, int selected_count) {
    char tag = items[selector].tag;
    if (tag == 0) {
        /* No group — nothing to do for untagged items. */
        return selected_count;
    }

    /* Check if all items in this group are already selected. */
    int all_selected = 1;
    int group_size = 0;
    for (int i = 0; i < count; i++) {
        if (items[i].tag == tag) {
            group_size++;
            if (!state[i].selected) {
                all_selected = 0;
            }
        }
    }

    if (all_selected && group_size > 0) {
        /* Deselect all items in this group. */
        for (int i = 0; i < count; i++) {
            if (items[i].tag == tag) {
                state[i].selected = 0;
                selected_count--;
            }
        }
    } else {
        /* Select all items in this group. */
        for (int i = 0; i < count; i++) {
            if (items[i].tag == tag && !state[i].selected) {
                state[i].selected = 1;
                selected_count++;
            }
        }
    }

    return selected_count;
}

/* Inline-mode interactive restore.
 * Renders at the current cursor position instead of alternate screen. */
static int interactive_restore_inline(rb_item_t *items, int count,
                                      const int *tag_counts,
                                      const char *granularity, int grouped) {
    (void)granularity;
    (void)grouped;
    (void)tag_counts;

    /* If the full frame exceeds the available height from the cursor
     * position, pre-scroll the buffer so the saved cursor position
     * lands inside the visible window.
     *
     * Save cursor at entry, emit frame_height newlines to reserve buffer
     * space, restore back to entry, save again.  The second save is now
     * at the correct adjusted position — frame_height lines above the
     * original entry point, which is where the TUI will render. */
    int frame_height = count + 5;  /* title + separator + items + separator + help + selected row */

    COORD screen_size = { 80, 25 };
    COORD cursor_pos = { 0, 0 };
    if (get_console_size(&screen_size, &cursor_pos) != 0) {
        fprintf(stderr, "undo: cannot detect terminal size, falling back to default.\n");
        screen_size.Y = 25;
    }
    int avail = (int)screen_size.Y - (int)cursor_pos.Y;

    printf(ANSI_CURSOR_SAVE);          /* 1. store original cursor */

    if (frame_height > avail) {
        for (int i = 0; i < frame_height; i++) {
            putchar('\n');                  /* 2. emit frame_height eols */
        }

        printf(ANSI_CURSOR_RESTORE);       /* 3. restore to original */

        int diff = (frame_height - avail) + 1;
        printf("\x1b[%dA", diff);

        printf(ANSI_CURSOR_SAVE);          /* 4. store adjusted position */
    }
    fflush(stdout);

    /* Reserve 5 rows: title + separator + separator + help + selected row. */
    int viewport_rows = (int)screen_size.Y - 5;
    if (viewport_rows < 3) viewport_rows = 3;
    if (viewport_rows > 100) viewport_rows = 100;

    /* Allocate per-item selection state. */
    interactive_item_t *state = (interactive_item_t *)calloc((size_t)count, sizeof(interactive_item_t));
    if (!state) {
        fprintf(stderr, "undo: out of memory\n");
        interactive_cleanup(1);
        return 1;
    }

    int selector = 0;
    int selected_count = 0;
    int cancelled = 0;
    int start = 0;
    int last_rows = 0;   /* rows of the most recently rendered frame */

    while (1) {
        /* Restore cursor to the entry point and clear below it. */
        printf(ANSI_CURSOR_RESTORE "\x1b[J");

        /* Hide cursor, render, then show cursor. */
        printf(ANSI_CURSOR_HIDE);

        last_rows = render_inline_frame(items, count, state,
                                        selector, selected_count,
                                        viewport_rows, &start);

        printf(ANSI_CURSOR_SHOW);

        /* Flush and wait for input. */
        fflush(stdout);

        /* Read keypress. */
        int ch = _getch();

        if (ch == ' ') {
            /* Shift+Space — select/deselect entire group.
             * Plain Space toggles individual item; Shift+Space toggles the group.
             * Detect Shift via GetKeyState on the Shift key (virtual key 0x10). */
            SHORT shift_state = GetKeyState(VK_SHIFT);
            if (shift_state & 0x80) {
                /* Shift is held — toggle group selection. */
                selected_count = toggle_group_selection(items, state, count,
                                                         selector, selected_count);
            } else {
                /* Plain Space — toggle individual item. */
                if (state[selector].selected) {
                    state[selector].selected = 0;
                    selected_count--;
                } else {
                    state[selector].selected = 1;
                    selected_count++;
                }
            }
        } else if (ch == 0) {
            /* 0 is a prefix byte for some keys (e.g. Ctrl+Space in some
             * terminals, F1-F10 in ANSI mode). Consume and ignore the second
             * byte so the console input buffer stays in sync. */
            (void)_getch();
        } else if (ch == 0xe0) {
            /* Extended key (arrow keys, etc.). */
            int ext = _getch();
            switch (ext) {
                case 0x48:  /* Up arrow */
                    if (selector > 0) selector--;
                    break;
                case 0x4B:  /* Left arrow */
                    if (selector > 0) selector--;
                    break;
                case 0x4D:  /* Right arrow */
                    if (selector < count - 1) selector++;
                    break;
                case 0x50:  /* Down arrow */
                    if (selector < count - 1) selector++;
                    break;
                case 0x47:  /* Home */
                    selector = 0;
                    break;
                case 0x4F:  /* End */
                    selector = count - 1;
                    break;
                case 0x49:  /* PgUp */
                    selector = (selector > viewport_rows) ? selector - viewport_rows : 0;
                    break;
                case 0x51:  /* PgDn */
                    selector = (selector + viewport_rows < count) ? selector + viewport_rows : count - 1;
                    break;
            }
        } else {
            switch (ch) {
                case 'q': case 'Q':
                case 27:  /* Esc */
                case 3:   /* Ctrl+C */
                    cancelled = 1;
                    goto end_loop;
                case '\r': case '\n':  /* Enter */
                    goto end_loop;
                case 'j': case 'J':
                    if (selector < count - 1) selector++;
                    break;
                case 'k': case 'K':
                    if (selector > 0) selector--;
                    break;
                case 'g':
                    selector = 0;
                    break;
                case 'G':
                    selector = count - 1;
                    break;
                case '+': case '=':  /* PgDn */
                    selector = (selector + viewport_rows < count) ? selector + viewport_rows : count - 1;
                    break;
                case '-':
                    selector = (selector > viewport_rows) ? selector - viewport_rows : 0;
                    break;
            }
        }
    }
end_loop:

#ifdef UNDO_LEAVE_INLINE
    /* Move cursor below the rendered TUI (we are at the entry point after
     * the last restore) so restore messages and the shell prompt appear
     * below. Use the rows actually rendered — the viewport may have
     * clipped the frame shorter than the full item count. */
    printf(ANSI_CURSOR_RESTORE "\x1b[%dB", last_rows > 0 ? last_rows : frame_height);
#else
    /* Clear the TUI, leaving the terminal clean. */
    (void)last_rows;  /* only used by the UNDO_LEAVE_INLINE branch above */
    printf(ANSI_CURSOR_RESTORE "\x1b[J");
#endif
    /* Tear down the TUI before restoring so conflict prompts render on the
     * normal screen and getchar() input is not mixed with TUI key handling. */
    interactive_cleanup(1);
    fflush(stdout);

    if (cancelled) {
        free(state);
        return -1;
    }

    /* Restore selected items. */
    if (selected_count == 0) {
        fprintf(stderr, "undo: no items selected.\n");
        free(state);
        return 1;
    }

    /* Collect selected indices and restore. */
    int restore_failed = 0;
    for (int i = 0; i < count; i++) {
        if (state[i].selected) {
            printf("Restoring %s ... ", items[i].path);
            int ret = restore_item_by_shell_item(items[i].pItem, items[i].path);
            if (ret == 0) {
                printf("OK\n");
            } else {
                printf("FAILED\n");
                restore_failed = 1;
            }
        }
    }

    free(state);
    return restore_failed ? 1 : 0;
}
/* Ctrl+C / Ctrl+Break handler.
 * Deliberately avoids stdio (printf from a signal handler is unsafe):
 * writes the terminal-reset escape directly to the console handle. */
static void interactive_signal_handler(int sig) {
    (void)sig;
    static const char seq_inline[] = "\x1b[?25h\x1b[0m";         /* show cursor, reset SGR */
    static const char seq_alt[] = "\x1b[?1049l\x1b[?25h\x1b[0m"; /* + leave alt screen */
    const char *seq = g_inline_active ? seq_inline : seq_alt;
    HANDLE h = GetStdHandle(STD_OUTPUT_HANDLE);
    if (h != NULL && h != INVALID_HANDLE_VALUE) {
        DWORD written = 0;
        WriteFile(h, seq, (DWORD)(sizeof(seq) - 1), &written, NULL);
    }
    exit(1);
}

static int interactive_restore_impl(rb_item_t *items, int count,
                                    const int *tag_counts,
                                    const char *granularity, int grouped,
                                    int inline_mode);

/* Main interactive restore function. Returns 0=success, 1=failure, -1=cancelled.
 * Installs the terminal-cleanup signal handler for the TUI's duration and
 * restores the previous handlers afterwards, so a later Ctrl+C during batch
 * restore does not emit stray escape sequences. */
static int interactive_restore(rb_item_t *items, int count,
                               const int *tag_counts,
                               const char *granularity, int grouped,
                               int inline_mode) {
    void (*prev_int)(int) = signal(SIGINT, interactive_signal_handler);
#ifdef SIGBREAK
    void (*prev_break)(int) = signal(SIGBREAK, interactive_signal_handler);
#endif

    int rc = interactive_restore_impl(items, count, tag_counts,
                                      granularity, grouped, inline_mode);

    signal(SIGINT, prev_int);
#ifdef SIGBREAK
    signal(SIGBREAK, prev_break);
#endif
    return rc;
}

static int interactive_restore_impl(rb_item_t *items, int count,
                                    const int *tag_counts,
                                    const char *granularity, int grouped,
                                    int inline_mode) {
    (void)granularity;
    (void)grouped;
    (void)tag_counts;
    if (count == 0) {
        fprintf(stderr, "undo: Recycle Bin is empty.\n");
        return 0;
    }

    /* Decide whether to use inline mode. */
    int use_inline = 0;
    if (inline_mode == 1) {
        use_inline = 1;
    } else if (inline_mode == 2) {
        /* Auto: check if total height fits in 50% of terminal. */
        COORD screen_size = { 80, 25 };
        if (get_console_size(&screen_size, NULL) == 0) {
            int total_rows = count + 5;  /* title + separator + items + separator + help + selected row */
            if (total_rows <= (int)(screen_size.Y * 0.5)) {
                use_inline = 1;
            }
        }
    }
    g_inline_active = use_inline;

    if (use_inline) {
        return interactive_restore_inline(items, count, tag_counts, granularity, grouped);
    }

    /* ---- Alternate-screen path (original behavior) ---- */

    /* Hide cursor. */
    printf(ANSI_CURSOR_HIDE);
    /* Enter alternate screen buffer — eliminates flicker entirely. */
    printf(ANSI_ALT_SCREEN);
    fflush(stdout);

    /* Get terminal dimensions. */
    COORD screen_size = { 80, 25 };
    if (get_console_size(&screen_size, NULL) != 0) {
        fprintf(stderr, "undo: cannot detect terminal size, falling back to default.\n");
    }

    /* Reserve 5 rows: title + separator + separator + help + selected row. */
    int viewport_rows = (int)screen_size.Y - 5;
    if (viewport_rows < 3) viewport_rows = 3;
    if (viewport_rows > 100) viewport_rows = 100;

    /* Allocate per-item selection state. */
    interactive_item_t *state = (interactive_item_t *)calloc((size_t)count, sizeof(interactive_item_t));
    if (!state) {
        fprintf(stderr, "undo: out of memory\n");
        interactive_cleanup(0);
        return 1;
    }

    int selector = 0;
    int selected_count = 0;
    int cancelled = 0;
    int start = 0;

    while (1) {
        render_frame(items, count, state, selector, selected_count,
                     viewport_rows, &start);

        /* Flush and wait for input. */
        fflush(stdout);

        /* Read keypress. */
        int ch = _getch();

        if (ch == ' ') {
            /* Shift+Space — select/deselect entire group.
             * Plain Space toggles individual item; Shift+Space toggles the group.
             * Detect Shift via GetKeyState on the Shift key (virtual key 0x10). */
            SHORT shift_state = GetKeyState(VK_SHIFT);
            if (shift_state & 0x80) {
                /* Shift is held — toggle group selection. */
                selected_count = toggle_group_selection(items, state, count,
                                                         selector, selected_count);
            } else {
                /* Plain Space — toggle individual item. */
                if (state[selector].selected) {
                    state[selector].selected = 0;
                    selected_count--;
                } else {
                    state[selector].selected = 1;
                    selected_count++;
                }
            }
        } else if (ch == 0) {
            /* 0 is a prefix byte for some keys (e.g. Ctrl+Space in some
             * terminals, F1-F10 in ANSI mode). Consume and ignore the second
             * byte so the console input buffer stays in sync. */
            (void)_getch();
        } else if (ch == 0xe0) {
            /* Extended key (arrow keys, etc.). */
            int ext = _getch();
            switch (ext) {
                case 0x48:  /* Up arrow */
                    if (selector > 0) selector--;
                    break;
                case 0x4B:  /* Left arrow */
                    if (selector > 0) selector--;
                    break;
                case 0x4D:  /* Right arrow */
                    if (selector < count - 1) selector++;
                    break;
                case 0x50:  /* Down arrow */
                    if (selector < count - 1) selector++;
                    break;
                case 0x47:  /* Home */
                    selector = 0;
                    break;
                case 0x4F:  /* End */
                    selector = count - 1;
                    break;
                case 0x49:  /* PgUp */
                    selector = (selector > viewport_rows) ? selector - viewport_rows : 0;
                    break;
                case 0x51:  /* PgDn */
                    selector = (selector + viewport_rows < count) ? selector + viewport_rows : count - 1;
                    break;
            }
        } else {
            switch (ch) {
                case 'q': case 'Q':
                case 27:  /* Esc */
                case 3:   /* Ctrl+C */
                    cancelled = 1;
                    goto end_loop;
                case '\r': case '\n':  /* Enter */
                    goto end_loop;
                case 'j': case 'J':
                    if (selector < count - 1) selector++;
                    break;
                case 'k': case 'K':
                    if (selector > 0) selector--;
                    break;
                case 'g':
                    selector = 0;
                    break;
                case 'G':
                    selector = count - 1;
                    break;
                case '+': case '=':  /* PgDn */
                    selector = (selector + viewport_rows < count) ? selector + viewport_rows : count - 1;
                    break;
                case '-':
                    selector = (selector > viewport_rows) ? selector - viewport_rows : 0;
                    break;
            }
        }
    }

end_loop:
    /* Leave the alternate screen before restoring so conflict prompts render
     * on the normal screen. */
    interactive_cleanup(0);

    if (cancelled) {
        free(state);
        return -1;
    }

    /* Restore selected items. */
    if (selected_count == 0) {
        fprintf(stderr, "undo: no items selected.\n");
        free(state);
        return 1;
    }

    /* Collect selected indices and restore. */
    int restore_failed = 0;
    for (int i = 0; i < count; i++) {
        if (state[i].selected) {
            printf("Restoring %s ... ", items[i].path);
            int ret = restore_item_by_shell_item(items[i].pItem, items[i].path);
            if (ret == 0) {
                printf("OK\n");
            } else {
                printf("FAILED\n");
                restore_failed = 1;
            }
        }
    }

    free(state);
    return restore_failed ? 1 : 0;
}

#endif /* UNDO_INTERACTIVE_MODE */

/* Print a single rb_item_t entry.
 * prefix   — e.g. "restoring " or ""
 * show_grp — 1 to append group count in parens, 0 to show tag only.
 * aligned  — 1 for fixed-width columns (listing), 0 for compact (restore/selection). */
static void print_file_entry(const rb_item_t *item, const int *tag_counts,
                             const char *prefix, int show_grp, int aligned,
                             int trailing_nl) {
    char *size_str = human_size(item->size);
    char *disp_time = format_display_time(&item->deleted);
    const char *tag_color = (color_enabled() && item->tag)
                                ? group_color(item->tag) : NULL;

    if (tag_color) {
        printf("%s", tag_color);
    }

    /* Index — bold when color enabled. */
    if (aligned) {
        if (color_enabled()) {
            printf(ANSI_BOLD "%s#%-3d" ANSI_BOLD_OFF, prefix ? prefix : "",
                   (int)(item->index + 1));
        } else {
            printf("%s#%-3d", prefix ? prefix : "", (int)(item->index + 1));
        }
        /* Fixed-width columns for listing — colorize when item has tag. */
        if (color_enabled() && item->tag) {
            printf(" %s%10s    %s%-19s",
                   tag_color, size_str ? size_str : "N/A",
                   tag_color, disp_time ? disp_time : "N/A");
        } else {
            printf(" %10s    %-19s", size_str ? size_str : "N/A",
                   disp_time ? disp_time : "N/A");
        }
    } else {
        if (color_enabled()) {
            printf(ANSI_BOLD "%s#%d" ANSI_BOLD_OFF, prefix ? prefix : "",
                   (int)(item->index + 1));
        } else {
            printf("%s#%d", prefix ? prefix : "", (int)(item->index + 1));
        }
        /* Compact format for restore/selection. */
        if (color_enabled() && item->tag) {
            printf(" %s%s", tag_color,
                   size_str ? size_str : "N/A");
        } else {
            printf(" %s", size_str ? size_str : "N/A");
        }
        if (color_enabled() && item->tag) {
            printf(" %s%s", tag_color,
                   disp_time ? disp_time : "N/A");
        } else {
            printf(" %s", disp_time ? disp_time : "N/A");
        }
    }

    /* Tag column — always reserve space for alignment. */
    if (item->tag && item->tag >= 'A' && item->tag <= 'Z') {
        int tc = tag_counts[(unsigned char)(item->tag - 'A')];
        if (color_enabled()) {
            printf(" " ANSI_BOLD "%s", tag_color);
            if (show_grp && tc > 1) {
                printf("#%c (%d)", item->tag, tc);
            } else {
                printf("#%c", item->tag);
            }
            printf("\x1b[22m");
        } else {
            if (show_grp && tc > 1) {
                printf(" #%c (%d)", item->tag, tc);
            } else {
                printf(" #%c", item->tag);
            }
        }
    } else {
        /* No tag — pad to same width as " #X" for alignment. */
        printf("   ");
    }

    /* Path — colorized when item has a tag; always reset before newline. */
    /* Truncate long paths to fit the terminal width. */
    char path_buf[1024];
    int prefix_chars = 4 + 34 + 4 + 3; /* index + size+time + tag + path prefix */
    COORD size = {0};
    int avail_width = 80;
    if (get_console_size(&size, NULL) == 0) {
        avail_width = (int)size.X;
    }
    truncate_path(item->path, path_buf, sizeof(path_buf), avail_width, prefix_chars);

    if (color_enabled() && item->tag) {
        printf("   %s%s", tag_color, path_buf);
        printf(ANSI_RESET);
    } else {
        printf("   %s", path_buf);
        printf(ANSI_RESET);
    }
    if (trailing_nl) {
        printf("\n");
    }

    free(size_str);
    free(disp_time);
}

/* ------------------------------------------------------------------ */
/* Listing.                                                           */
/* ------------------------------------------------------------------ */

static void print_listing(rb_item_t *items, int count,
                          const int *tag_counts, const char *granularity, int grouped) {
    for (int i = 0; i < count; i++) {
        print_file_entry(&items[i], tag_counts, NULL, 0, 1, 1);
    }

    if (grouped && count > 0) {
        /* Group counts by tag. */
        char tags[26] = { 0 };
        int counts[26] = { 0 };
        int unique = 0;
        for (int i = 0; i < count; i++) {
            char t = items[i].tag;
            if (t == 0) continue;
            int found = -1;
            for (int u = 0; u < unique; u++) {
                if (tags[u] == t) {
                    found = u;
                    break;
                }
            }
            if (found >= 0) {
                counts[found]++;
            } else {
                tags[unique] = t;
                counts[unique] = 1;
                unique++;
            }
        }

        if (color_enabled()) {
            printf("\n-- groups (--granularity %s) --\n", granularity);
            for (int u = 0; u < unique; u++) {
                printf("  %s[#%c]%s %d\n",
                       group_colors[(unsigned char)(tags[u] - 'A') % GROUP_COLOR_COUNT],
                       tags[u], ANSI_RESET, counts[u]);
            }
        } else {
            printf("\n-- groups (--granularity %s) --\n", granularity);
            for (int u = 0; u < unique; u++) {
                printf("  [#%c] %d\n", tags[u], counts[u]);
            }
        }
    }
}

/* ------------------------------------------------------------------ */
/* Restore.                                                           */
/* ------------------------------------------------------------------ */

/* Interactive conflict resolution dialog shown when a destination file
 * already exists during restore.  Returns:
 *   0 = overwrite, 1 = rename, 2 = ignore, -1 = abort. */
static int prompt_conflict(const char *path) {
    printf("\nFile already exists at: %s\n", path);
    printf("  [o] overwrite (replace existing file)\n");
    printf("  [r] rename restored file (append (1), (2), etc.)\n");
    printf("  [i] ignore (skip this file)\n");
    printf("  [a] abort all restores\n");
    printf("Choice: ");
    fflush(stdout);

    int response = getchar();
    if (response == EOF) {
        return 2; /* ignore on EOF */
    }
    /* Discard rest of line. */
    int c;
    while ((c = getchar()) != '\n' && c != EOF) { /* discard */ }

    switch (response) {
        case 'o': case 'O': return 0;
        case 'r': case 'R': return 1;
        case 'i': case 'I': return 2;
        case 'a': case 'A': return -1;
        default: return 2; /* default to ignore on bad input */
    }
}

/* Build a new path by inserting (N) before the extension. */
static char *build_renamed_path(const char *original_path, int number) {
    /* Find the last dot for the extension. */
    const char *last_dot = strrchr(original_path, '.');
    const char *last_slash = strrchr(original_path, '\\');

    /* Only use extension if there is a dot after the last slash. */
    if (last_dot == NULL || (last_slash != NULL && last_dot <= last_slash)) {
        last_dot = NULL;
    }

    size_t base_len = last_dot ? (size_t)(last_dot - original_path) : strlen(original_path);
    size_t ext_len = last_dot ? strlen(last_dot) : 0;

    /* Format: base + " (N)" + ext */
    char num_buf[16];
    int num_len = snprintf(num_buf, sizeof(num_buf), " (%d)", number);

    size_t total = base_len + (size_t)num_len + ext_len + 1;
    char *result = (char *)malloc(total);
    if (result == NULL) return NULL;

    memcpy(result, original_path, base_len);
    memcpy(result + base_len, num_buf, (size_t)num_len);
    if (ext_len > 0) {
        memcpy(result + base_len + (size_t)num_len, last_dot, ext_len);
    }
    result[base_len + (size_t)num_len + ext_len] = '\0';
    return result;
}

/* Recursively create every missing component of a directory path
 * (mkdir -p semantics).
 * dir_path — NUL-terminated wide directory path.
 * Returns 0 on success (all components exist afterwards), -1 on failure. */
static int ensure_parent_dirs(const wchar_t *dir_path) {
    if (dir_path == NULL || *dir_path == L'\0') return 0;

    wchar_t *buf = _wcsdup(dir_path);
    if (buf == NULL) return -1;

    int result = 0;
    for (wchar_t *p = buf + 1; *p != L'\0' && result == 0; p++) {
        if (*p == L'\\') {
            *p = L'\0';
            if (GetFileAttributesW(buf) == INVALID_FILE_ATTRIBUTES) {
                if (!CreateDirectoryW(buf, NULL) &&
                    GetFileAttributesW(buf) == INVALID_FILE_ATTRIBUTES) {
                    result = -1;
                }
            }
            *p = L'\\';
        }
    }
    /* Final component (unless the path ends with a backslash). */
    if (result == 0) {
        size_t len = wcslen(buf);
        if (len > 0 && buf[len - 1] != L'\\' &&
            GetFileAttributesW(buf) == INVALID_FILE_ATTRIBUTES) {
            if (!CreateDirectoryW(buf, NULL) &&
                GetFileAttributesW(buf) == INVALID_FILE_ATTRIBUTES) {
                result = -1;
            }
        }
    }
    free(buf);
    return result;
}

/* Returns 1 if a file or directory exists at the given wide path, 0 otherwise. */
static int dest_exists(const wchar_t *full_path) {
    return GetFileAttributesW(full_path) != INVALID_FILE_ATTRIBUTES;
}

/* Move a Recycle Bin item into the destination folder under the given name.
 * Returns 0 on success, 2 if the destination is in use (sharing violation),
 * 1 on any other failure. */
static int move_item_to_folder(IShellItem *pItem, IShellItem *pDestFolder,
                               const wchar_t *wNewName) {
    IFileOperation *pFileOp = NULL;
    HRESULT hr = CoCreateInstance(&CLSID_FileOperation, NULL, CLSCTX_INPROC_SERVER,
                                  &IID_IFileOperation, (void **)&pFileOp);
    if (FAILED(hr)) return 1;

    /* Suppress UI dialogs so restore works non-interactively. */
    pFileOp->lpVtbl->SetOperationFlags(pFileOp,
        FOF_ALLOWUNDO | FOF_NOCONFIRMATION | FOF_SILENT);
    hr = pFileOp->lpVtbl->MoveItem(pFileOp, pItem, pDestFolder, wNewName, NULL);
    if (SUCCEEDED(hr)) {
        hr = pFileOp->lpVtbl->PerformOperations(pFileOp);
    }
    pFileOp->lpVtbl->Release(pFileOp);

    if (FAILED(hr)) {
        return (HRESULT_CODE(hr) == ERROR_SHARING_VIOLATION) ? 2 : 1;
    }
    return 0;
}

/* Permanently delete the item at the given full path
 * (overwrite semantics — deliberately no FOF_ALLOWUNDO).
 * Returns 0 on success, 1 on failure. */
static int delete_dest_item(const wchar_t *wFullItemPath) {
    IShellItem *pDestItem = NULL;
    HRESULT hr = SHCreateItemFromParsingName(wFullItemPath, NULL,
                                             &IID_IShellItem, (void **)&pDestItem);
    if (FAILED(hr)) return 1;

    IFileOperation *pFileOp = NULL;
    hr = CoCreateInstance(&CLSID_FileOperation, NULL, CLSCTX_INPROC_SERVER,
                          &IID_IFileOperation, (void **)&pFileOp);
    if (FAILED(hr)) {
        pDestItem->lpVtbl->Release(pDestItem);
        return 1;
    }

    pFileOp->lpVtbl->SetOperationFlags(pFileOp, FOF_NOCONFIRMATION | FOF_SILENT);
    hr = pFileOp->lpVtbl->DeleteItem(pFileOp, pDestItem, NULL);
    if (SUCCEEDED(hr)) {
        hr = pFileOp->lpVtbl->PerformOperations(pFileOp);
    }
    pFileOp->lpVtbl->Release(pFileOp);
    pDestItem->lpVtbl->Release(pDestItem);
    return FAILED(hr) ? 1 : 0;
}

static int restore_item_by_shell_item(IShellItem *pItem, const char *path) {
    /* Split the path into parent directory and filename. */
    char *path_copy = strdup(path);
    if (path_copy == NULL) return -1;

    char *last_slash = strrchr(path_copy, '\\');
    int has_dir = (last_slash != NULL);
    char *filename;
    if (has_dir) {
        *last_slash = '\0';
        filename = last_slash + 1;
    } else {
        filename = path_copy;
    }

    /* Convert directory and filename to wide strings, sized dynamically. */
    int dlen = MultiByteToWideChar(CP_ACP, 0, path_copy, -1, NULL, 0);
    int flen = MultiByteToWideChar(CP_ACP, 0, filename, -1, NULL, 0);
    if (dlen <= 0 || flen <= 0) {
        free(path_copy);
        return 1;
    }
    wchar_t *wdir = (wchar_t *)malloc(sizeof(wchar_t) * (size_t)dlen);
    wchar_t *wname = (wchar_t *)malloc(sizeof(wchar_t) * (size_t)flen);
    if (wdir == NULL || wname == NULL) {
        free(path_copy);
        free(wdir);
        free(wname);
        return 1;
    }
    MultiByteToWideChar(CP_ACP, 0, path_copy, -1, wdir, dlen);
    MultiByteToWideChar(CP_ACP, 0, filename, -1, wname, flen);
    /* path_copy stays alive here: 'filename' points into it and the rename
     * loop below reads it. It is freed on every exit path. */

    /* Items without a directory component restore into the current directory. */
    if (!has_dir) {
        DWORD cwd_len = GetCurrentDirectoryW(0, NULL);
        wchar_t *cwd = NULL;
        if (cwd_len > 0) {
            cwd = (wchar_t *)malloc(sizeof(wchar_t) * (size_t)cwd_len);
            if (cwd != NULL && GetCurrentDirectoryW(cwd_len, cwd) == 0) {
                free(cwd);
                cwd = NULL;
            }
        }
        free(wdir);
        if (cwd == NULL) {
            free(wname);
            return 1;
        }
        wdir = cwd;
    }

    /* Build the full destination path used for the existence check. */
    size_t full_len = wcslen(wdir) + 1 + wcslen(wname) + 1;
    wchar_t *wfull = (wchar_t *)malloc(sizeof(wchar_t) * full_len);
    if (wfull == NULL) {
        free(path_copy);
        free(wdir);
        free(wname);
        return 1;
    }
    {
        size_t dl = wcslen(wdir);
        memcpy(wfull, wdir, dl * sizeof(wchar_t));
        wfull[dl] = L'\\';
        memcpy(wfull + dl + 1, wname, (wcslen(wname) + 1) * sizeof(wchar_t));
    }

    /* Check for a destination conflict before creating anything.
     * choice: -1 = abort, 0 = overwrite, 1 = rename, 2 = ignore, 3 = no conflict. */
    int choice;
    if (dest_exists(wfull)) {
        if (g_quiet_mode) {
            choice = 1; /* quiet mode: auto-rename, never prompt */
        } else {
            choice = prompt_conflict(path);
        }
    } else {
        choice = 3;
    }

    if (choice == -1) {
        /* User aborted all restores. */
        free(path_copy);
        free(wdir);
        free(wname);
        free(wfull);
        return -1;
    }
    if (choice == 2) {
        /* Ignore: skip this item (treat as success) without creating directories. */
        free(path_copy);
        free(wdir);
        free(wname);
        free(wfull);
        return 0;
    }

    /* Make sure the entire parent path exists (fix 4.3, now recursive).
     * On a conflict the parent exists by definition, so this only runs
     * when there was no conflict. */
    if (choice == 3 && ensure_parent_dirs(wdir) != 0) {
        fprintf(stderr, "undo: warning: failed to create parent directory for '%s'\n", path);
        free(path_copy);
        free(wdir);
        free(wname);
        free(wfull);
        return 1;
    }

    /* Resolve the destination folder shell item. */
    IShellItem *pDestFolder = NULL;
    HRESULT hr = SHCreateItemFromParsingName(wdir, NULL, &IID_IShellItem, (void **)&pDestFolder);
    if (FAILED(hr)) {
        fprintf(stderr, "undo: '%s': cannot access destination folder\n", path);
        free(path_copy);
        free(wdir);
        free(wname);
        free(wfull);
        return 1;
    }

    int ret = 1;

    if (choice == 0) {
        /* Overwrite: permanently remove the existing destination item first. */
        if (delete_dest_item(wfull) != 0) {
            fprintf(stderr, "undo: '%s': failed to remove existing destination\n", path);
            goto cleanup;
        }
        ret = move_item_to_folder(pItem, pDestFolder, wname);
    } else if (choice == 1) {
        /* Rename: try appending (1), (2), etc., skipping names that are taken.
         * Each attempt uses a fresh IFileOperation so failed attempts leave
         * nothing queued behind. */
        int moved = 0;
        for (int n = 1; n <= 999 && !moved; n++) {
            char *new_name = build_renamed_path(filename, n);
            if (new_name == NULL) continue;

            int wn_len = MultiByteToWideChar(CP_ACP, 0, new_name, -1, NULL, 0);
            if (wn_len <= 0) {
                free(new_name);
                continue;
            }
            wchar_t *wnew = (wchar_t *)malloc(sizeof(wchar_t) * (size_t)wn_len);
            if (wnew == NULL) {
                free(new_name);
                continue;
            }
            MultiByteToWideChar(CP_ACP, 0, new_name, -1, wnew, wn_len);
            free(new_name);

            /* Skip candidate names that already exist at the destination. */
            size_t dl = wcslen(wdir);
            wchar_t *wcfull = (wchar_t *)malloc(sizeof(wchar_t) * (dl + (size_t)wn_len + 1));
            if (wcfull != NULL) {
                memcpy(wcfull, wdir, dl * sizeof(wchar_t));
                wcfull[dl] = L'\\';
                memcpy(wcfull + dl + 1, wnew, (size_t)wn_len * sizeof(wchar_t));
                int taken = dest_exists(wcfull);
                free(wcfull);
                if (taken) {
                    free(wnew);
                    continue;
                }
            } else {
                /* Could not build the full path to test for a collision.
                 * Skip this candidate rather than risk overwriting an
                 * existing file with an unchecked move. */
                free(wnew);
                continue;
            }

            int mret = move_item_to_folder(pItem, pDestFolder, wnew);
            free(wnew);
            if (mret == 0) {
                moved = 1;
                ret = 0;
            } else if (mret == 2) {
                ret = 2;
                break;
            }
        }
        if (!moved && ret == 1) {
            fprintf(stderr, "undo: '%s': no available name after 999 attempts\n", path);
        }
    } else {
        /* No conflict (choice == 3): move under the original name. */
        ret = move_item_to_folder(pItem, pDestFolder, wname);
    }

    if (ret == 2) {
        /* Destination locked by another program — not a name conflict. */
        fprintf(stderr, "undo: '%s': destination is in use by another program\n", path);
        ret = 1;
    }

cleanup:
    pDestFolder->lpVtbl->Release(pDestFolder);
    free(path_copy);
    free(wdir);
    free(wname);
    free(wfull);
    return (ret == 0) ? 0 : 1;
}

static int do_restore(rb_item_t *items, int count, const char **args, int arg_count, int interactive_mode) {
#ifndef UNDO_INTERACTIVE_MODE
    (void)interactive_mode; /* only used by the interactive selector */
#endif
    if (arg_count == 0) return 1;

    /* Pre-count items per tag group. */
    int tag_counts[26] = { 0 };
    for (int i = 0; i < count; i++) {
        if (items[i].tag >= 'A' && items[i].tag <= 'Z') {
            tag_counts[(unsigned char)(items[i].tag - 'A')]++;
        }
    }

    int any_failed = 0;
    int abort_requested = 0;

    for (int a = 0; a < arg_count; a++) {
        const char *arg = args[a];

        /* Special marker for --all: #* (shell-safe). */
        if (strcmp(arg, "#*") == 0) {
            /* fix 4.6: ask for confirmation before bulk restore. */
            if (!g_quiet_mode) {
                printf("Restoring all %d items. Continue? (y/n) ", count);
                fflush(stdout);
                int response = getchar();
                if (response != 'y' && response != 'Y') {
                    printf("Aborted.\n");
                    return 0;
                }
                /* Discard rest of line. */
                int c;
                while ((c = getchar()) != '\n' && c != EOF) { /* discard */ }
            }

            for (int i = 0; i < count; i++) {
                print_file_entry(&items[i], tag_counts, "restoring ", 1, 0, 1);
                int ret = restore_item_by_shell_item(items[i].pItem, items[i].path);
                if (ret == -1) {
                    /* Abort requested by user during conflict dialog. */
                    fprintf(stderr, "undo: restore aborted for '%s'\n", items[i].path);
                    abort_requested = 1;
                    break;
                }
                if (ret != 0) {
                    fprintf(stderr, "undo: '%s': restore failed\n", items[i].path);
                    any_failed = 1;
                }
            }
            if (abort_requested) break;
            continue;
        }

        /* Try as tag range: #A-C, #1-3, etc. */
        int range_start = 0, range_end = 0, range_is_tag = 0;
        if (parse_range(arg, &range_start, &range_end, &range_is_tag)) {
            int found = 0;
            for (int i = 0; i < count; i++) {
                int item_val;
                if (range_is_tag) {
                    /* Tag range: compare tag chars. */
                    item_val = items[i].tag;
                } else {
                    /* Index range: compare 1-based index. */
                    item_val = (int)(items[i].index + 1);
                }
                if (item_val >= range_start && item_val <= range_end) {
                    print_file_entry(&items[i], tag_counts, "restoring ", 1, 0, 1);
                    int ret = restore_item_by_shell_item(items[i].pItem, items[i].path);
                    if (ret == -1) {
                        fprintf(stderr, "undo: restore aborted for '%s'\n", items[i].path);
                        abort_requested = 1;
                        break;
                    }
                    if (ret != 0) {
                        fprintf(stderr, "undo: '%s': restore failed\n", items[i].path);
                        any_failed = 1;
                    }
                    found = 1;
                }
            }
            if (abort_requested) break;
            if (!found) {
                fprintf(stderr, "undo: '%s': no items in range\n", arg);
                any_failed = 1;
            }
            continue;
        }

        /* Try as single tag. */
        char tag = parse_tag(arg);
        if (tag) {
            for (int i = 0; i < count; i++) {
                if (items[i].tag == tag) {
                    print_file_entry(&items[i], tag_counts, "restoring ", 1, 0, 1);
                    int ret = restore_item_by_shell_item(items[i].pItem, items[i].path);
                    if (ret == -1) {
                        fprintf(stderr, "undo: restore aborted for '%s'\n", items[i].path);
                        abort_requested = 1;
                        break;
                    }
                    if (ret != 0) {
                        fprintf(stderr, "undo: '%s': restore failed\n", items[i].path);
                        any_failed = 1;
                    }
                }
            }
            if (abort_requested) break;
            continue;
        }

        /* Try as numeric index. */
        DWORD idx = 0;
        if (parse_index(arg, &idx)) {
            for (int i = 0; i < count; i++) {
                if (items[i].index + 1 == idx) {
                    print_file_entry(&items[i], tag_counts, "restoring ", 1, 0, 1);
                    int ret = restore_item_by_shell_item(items[i].pItem, items[i].path);
                    if (ret == -1) {
                        fprintf(stderr, "undo: restore aborted for '%s'\n", items[i].path);
                        abort_requested = 1;
                    } else if (ret != 0) {
                        fprintf(stderr, "undo: '%s': restore failed\n", items[i].path);
                        any_failed = 1;
                    }
                    break;
                }
            }
            if (abort_requested) break;
            continue;
        }

        /* Try as path — use dynamic allocation for match indices (fix 5.5). */
        int match_capacity = 256;
        int *match_indices = (int *)malloc(sizeof(int) * (size_t)match_capacity);
        int match_count = 0;
        if (match_indices == NULL) {
            fprintf(stderr, "undo: out of memory\n");
            any_failed = 1;
            continue;
        }
        int match_oom = 0;
        for (int i = 0; i < count; i++) {
            if (rb_item_matches_path(&items[i], arg)) {
                if (match_count >= match_capacity) {
                    /* Grow only after a successful realloc; on failure stop
                     * collecting so we never write past match_capacity. */
                    int *tmp = (int *)realloc(match_indices, sizeof(int) * (size_t)match_capacity * 2);
                    if (tmp == NULL) {
                        fprintf(stderr, "undo: out of memory\n");
                        match_oom = 1;
                        break;
                    }
                    match_indices = tmp;
                    match_capacity *= 2;
                }
                match_indices[match_count] = i;
                match_count++;
            }
        }
        if (match_oom) {
            free(match_indices);
            any_failed = 1;
            continue;
        }

        if (match_count == 0) {
            fprintf(stderr, "undo: '%s': not found in Recycle Bin\n", arg);
            fflush(stderr);
            any_failed = 1;
        } else if (match_count == 1) {
            int i = match_indices[0];
            print_file_entry(&items[i], tag_counts, "restoring ", 1, 0, 1);
            int ret = restore_item_by_shell_item(items[i].pItem, items[i].path);
            if (ret == -1) {
                fprintf(stderr, "undo: restore aborted for '%s'\n", items[i].path);
                abort_requested = 1;
            } else if (ret != 0) {
                fprintf(stderr, "undo: '%s': restore failed\n", items[i].path);
                any_failed = 1;
            }
        } else {
            /* Multiple matches: prompt user to select. */
            if (!g_quiet_mode) {
                int sel = -1;

#ifdef UNDO_INTERACTIVE_MODE
                if (interactive_mode) {
                    /* Interactive mode: use arrow keys to select. */
                    /* Copy matching items to a temp array for the selector. */
                    rb_item_t *match_items = (rb_item_t *)malloc(sizeof(rb_item_t) * (size_t)match_count);
                    if (match_items) {
                        for (int m = 0; m < match_count; m++) {
                            match_items[m] = items[match_indices[m]];
                        }
                        sel = interactive_select_match(match_items, match_count, tag_counts);
                        free(match_items);
                    }
                } else
#endif
                {
                    /* Text input mode. */
                    printf("Multiple items match '%s'. Select one (#, all, or comma-separated):\n", arg);
                    for (int m = 0; m < match_count; m++) {
                        print_file_entry(&items[match_indices[m]], tag_counts, NULL, 1, 1, 1);
                    }
                    printf("> ");
                    fflush(stdout);

                    char line[256];
                    if (fgets(line, sizeof(line), stdin)) {
                        /* Remove trailing newline. */
                        line[strcspn(line, "\r\n")] = '\0';

                        if (strcmp(line, "all") == 0 || strcmp(line, "a") == 0) {
                            /* Restore all matches. */
                            for (int m = 0; m < match_count; m++) {
                                int i = match_indices[m];
                                print_file_entry(&items[i], tag_counts, "restoring ", 1, 0, 1);
                                int ret = restore_item_by_shell_item(items[i].pItem, items[i].path);
                                if (ret == -1) {
                                    fprintf(stderr, "undo: restore aborted for '%s'\n", items[i].path);
                                    abort_requested = 1;
                                    break;
                                }
                                if (ret != 0) {
                                    fprintf(stderr, "undo: '%s': restore failed\n", items[i].path);
                                    any_failed = 1;
                                }
                            }
                        } else {
                            /* Parse comma-separated indices or single index. */
                            char *saveptr = NULL;
                            char *token = strtok_s(line, ",", &saveptr);
                            while (token) {
                                /* Trim whitespace. */
                                while (*token == ' ') token++;
                                char *end = token + strlen(token) - 1;
                                while (end > token && *end == ' ') *end-- = '\0';

                                DWORD selected_idx = 0;
                                if (parse_index(token, &selected_idx)) {
                                    for (int m = 0; m < match_count; m++) {
                                        int i = match_indices[m];
                                        if (items[i].index + 1 == selected_idx) {
                                            print_file_entry(&items[i], tag_counts, "restoring ", 1, 0, 1);
                                            int ret = restore_item_by_shell_item(items[i].pItem, items[i].path);
                                            if (ret == -1) {
                                                fprintf(stderr, "undo: restore aborted for '%s'\n", items[i].path);
                                                abort_requested = 1;
                                            } else if (ret != 0) {
                                                fprintf(stderr, "undo: '%s': restore failed\n", items[i].path);
                                                any_failed = 1;
                                            }
                                            break;
                                        }
                                    }
                                }
                                token = strtok_s(NULL, ",", &saveptr);
                            }
                        }
                    }
                }

                /* Handle interactive selection result. */
                if (sel >= 0 && sel < match_count) {
                    int i = match_indices[sel];
                    print_file_entry(&items[i], tag_counts, "restoring ", 1, 0, 1);
                    int ret = restore_item_by_shell_item(items[i].pItem, items[i].path);
                    if (ret == -1) {
                        fprintf(stderr, "undo: restore aborted for '%s'\n", items[i].path);
                        abort_requested = 1;
                    } else if (ret != 0) {
                        fprintf(stderr, "undo: '%s': restore failed\n", items[i].path);
                        any_failed = 1;
                    }
                }
            } else {
                /* Quiet mode: restore first match. */
                int i = match_indices[0];
                print_file_entry(&items[i], tag_counts, "restoring ", 1, 0, 1);
                int ret = restore_item_by_shell_item(items[i].pItem, items[i].path);
                if (ret == -1) {
                    fprintf(stderr, "undo: restore aborted for '%s'\n", items[i].path);
                    abort_requested = 1;
                } else if (ret != 0) {
                    fprintf(stderr, "undo: '%s': restore failed\n", items[i].path);
                    any_failed = 1;
                }
            }
        }
        free(match_indices);
    }

    return (any_failed || abort_requested) ? 1 : 0;
}

/* ------------------------------------------------------------------ */
/* main.                                                              */
/* ------------------------------------------------------------------ */

#ifdef RECYCLER_UNIFIED
int undo_main(int argc, char *argv[]) {
#else
int main(int argc, char *argv[]) {
#endif
    /* fix 1.2: check CoInitialize return value. */
    HRESULT hr = CoInitialize(NULL);
    if (FAILED(hr)) {
        fprintf(stderr, "undo: COM initialization failed: 0x%08lx\n", (unsigned long)hr);
        return 1;
    }

    int list_mode = 0;
    int all_mode = 0;
    const char *granularity = "hour";
    const char *sort = "time";
    int grouped = 0;
    const char *selector = NULL;
    int interactive_mode = 0;

    static struct option long_options[] = {
        {"help", no_argument, 0, 'h'},
        {"list", no_argument, 0, 'l'},
        {"all", no_argument, 0, 'a'},
        {"quiet", no_argument, 0, 'q'},
        {"grouped", no_argument, 0, 'g'},
        {"granularity", required_argument, 0, 'G'},
        {"sort", required_argument, 0, 'S'},
        {"tag", required_argument, 0, 't'},
        {"color", required_argument, 0, 'C'},
        {"version", no_argument, 0, 'V'},
#ifdef UNDO_INTERACTIVE_MODE
        {"interactive", no_argument, 0, 'I'},
        {"inline", required_argument, 0, 'N'},
#endif
        {0, 0, 0, 0}
    };

    int opt;
    /* Check NO_COLOR environment variable (standard: if set and non-empty, disable color). */
    const char *no_color = getenv("NO_COLOR");
    if (no_color != NULL && no_color[0] != '\0') {
        g_color_mode = 0;
    } else {
        g_color_mode = 2; /* default: auto */
    }

    while ((opt = getopt_long(argc, argv, "alhqg:G:St:C:VIN", long_options, NULL)) != -1) {
        switch (opt) {
            case 'h':
#ifdef UNDO_INTERACTIVE_MODE
                printf("Usage: undo [-laqgIN] [-G granularity] [-S sort] [-t tag] [-C color] [#INDEX | #TAG | PATH] ...\n");
#else
                printf("Usage: undo [-laqg] [-G granularity] [-S sort] [-t tag] [-C color] [#INDEX | #TAG | PATH] ...\n");
#endif
                printf("\nBrowse and restore items from the Windows Recycle Bin.\n");
                printf("\nOptions:\n");
                printf("  -l, --list             list items in the Recycle Bin\n");
                printf("  -a, --all              restore all items (equivalent to #*)\n");
                printf("  -q, --quiet            suppress output (errors still go to stderr)\n");
                printf("  -g, --grouped          print per-tag counts alongside listing\n");
#ifdef UNDO_INTERACTIVE_MODE
                printf("  -I, --interactive      interactive selection mode\n");
                printf("  -N, --inline MODE      inline display: auto, always, never (default: auto)\n");
#endif
                printf("  -G, --granularity GRANULARITY\n");
                printf("                         grouping granularity: day, hour, minute (default: hour)\n");
                printf("  -S, --sort SORT        sort order: time, size, name (default: time)\n");
                printf("  -t, --tag TAG          restore every item in that deletion-time group (case-insensitive)\n");
                printf("  -C, --color COLOR      color output: auto, always, never\n");
                return 0;
            case 'V':
                printf("undo v0.1\n");
                CoUninitialize();
                return 0;
            case 'l':
                list_mode = 1;
                break;
            case 'a':
                all_mode = 1;
                break;
            case 'q':
                g_quiet_mode = 1;
                break;
            case 'g':
                grouped = 1;
                break;
            case 'G':
                granularity = optarg;
                break;
            case 'S':
                sort = optarg;
                break;
            case 't':
                selector = optarg;
                break;
            case 'C':
                if (parse_color(optarg) < 0) {
                    fprintf(stderr, "undo: invalid --color value '%s' (use auto, always, never)\n", optarg);
                    CoUninitialize();
                    return 1;
                }
                g_color_mode = parse_color(optarg);
                break;
#ifdef UNDO_INTERACTIVE_MODE
            case 'I':
                interactive_mode = 1;
                break;
            case 'N':
                if (parse_inline(optarg) < 0) {
                    fprintf(stderr, "undo: invalid --inline value '%s' (use auto, always, never)\n", optarg);
                    CoUninitialize();
                    return 1;
                }
                g_inline_mode = parse_inline(optarg);
                break;
#endif
            default:
#ifdef UNDO_INTERACTIVE_MODE
                fprintf(stderr, "Usage: undo [-laqgIN] [-G granularity] [-S sort] [-t tag] [-C color] [#INDEX | #TAG | PATH] ...\n"
#else
                fprintf(stderr, "Usage: undo [-l] [-q] [--all] [#INDEX | #TAG | PATH] ...\n"
#endif
                                "       undo -l [FILTER] [--all] [--granularity {day,hour,minute}] [--sort {time,size,name}] [--grouped] [--color {auto,always,never}]\n");
                CoUninitialize();
                return 1;
        }
    }

    if (optind < argc) {
        selector = argv[optind];
    }

    /* Default action: list if no restore arguments given. */
    if (!list_mode && !all_mode && selector == NULL) {
        list_mode = 1;
    }

    rb_item_t *items = enumerate_recycle_bin();
    if (items == NULL) {
        fprintf(stderr, "undo: cannot read Recycle Bin\n");
        CoUninitialize();
        return 1;
    }

    int rc = 0;
    if (g_rb_count == 0) {
        /* Empty Recycle Bin. */
        if (list_mode || all_mode) {
            /* No output, just exit 0. */
        } else if (selector != NULL) {
            fprintf(stderr, "undo: '%s': not found in Recycle Bin\n", selector);
            rc = 1;
        }
        free(items);
        CoUninitialize();
        return rc;
    }
    if (list_mode) {
        if (strcmp(sort, "size") == 0) {
            qsort(items, (size_t)g_rb_count, sizeof(rb_item_t), rb_item_cmp_size);
        } else if (strcmp(sort, "name") == 0) {
            qsort(items, (size_t)g_rb_count, sizeof(rb_item_t), rb_item_cmp_name);
        } else {
            /* default: sort by time descending (newest first) */
            qsort(items, (size_t)g_rb_count, sizeof(rb_item_t), rb_item_cmp_time);
        }

        /* Assign tags based on user-specified granularity. */
        assign_tags(items, g_rb_count, granularity);

        /* Final list: sort by time descending (newest first).
         * Tags are annotations only; the output order is purely time-based. */
        qsort(items, (size_t)g_rb_count, sizeof(rb_item_t), rb_item_cmp_time);

        /* Reassign sequential indices after final time sort. */
        for (int i = 0; i < g_rb_count; i++) {
            items[i].index = (DWORD)i;
        }

        /* Pre-count items per tag group (across the full list). */
        int tag_counts[26] = { 0 };
        for (int i = 0; i < g_rb_count; i++) {
            if (items[i].tag >= 'A' && items[i].tag <= 'Z') {
                tag_counts[(unsigned char)(items[i].tag - 'A')]++;
            }
        }

#ifdef UNDO_INTERACTIVE_MODE
        if (interactive_mode) {
            int rc = interactive_restore(items, g_rb_count, tag_counts, granularity, grouped, g_inline_mode);
            if (rc < 0) {
                /* User cancelled. */
            }
            free(items);
            CoUninitialize();
            return rc < 0 ? 0 : rc;
        }
#endif

        /* Apply tag filter if specified via --tag, or path pattern filter. */
        char filter_tag = 0;
        if (selector != NULL) {
            filter_tag = parse_tag(selector);
        }

        if (filter_tag) {
            /* Filter by tag — print only matching items, keeping original indices. */
            int found = 0;
            for (int i = 0; i < g_rb_count; i++) {
                if (items[i].tag == filter_tag) {
                    print_listing(&items[i], 1, tag_counts, granularity, 0);
                    found = 1;
                }
            }
            if (!found) {
                fprintf(stderr, "undo: no items match tag #%c\n", filter_tag);
            }
        } else if (selector != NULL) {
            /* Path pattern filter (supports * and ?), tries full path then basename. */
            int found = 0;
            for (int i = 0; i < g_rb_count; i++) {
                int matched = str_wildcmp(selector, items[i].path);
                if (!matched) {
                    /* Try basename match. */
                    const char *slash = strrchr(items[i].path, '\\');
                    if (slash) {
                        matched = str_wildcmp(selector, slash + 1);
                    }
                }
                if (matched) {
                    print_listing(&items[i], 1, tag_counts, granularity, 0);
                    found = 1;
                }
            }
            if (!found) {
                fprintf(stderr, "undo: no items match pattern '%s'\n", selector);
                rc = 1;
            }
        } else {
            print_listing(items, (int)g_rb_count, tag_counts, granularity, grouped);
        }
    } else {
        /* Assign tags based on default granularity (hour) for restore. */
        assign_tags(items, g_rb_count, "hour");

        /* Final list: sort by time descending (newest first).
         * Tags are annotations only. */
        qsort(items, (size_t)g_rb_count, sizeof(rb_item_t), rb_item_cmp_time);

        /* Reassign sequential indices after final time sort. */
        for (int i = 0; i < g_rb_count; i++) {
            items[i].index = (DWORD)i;
        }

        /* Collect all positional arguments for multi-item restore. */
        int arg_count = argc - optind;
        if (all_mode) {
            /* --all: pass "#*" as the special marker. */
            const char *all_marker = "#*";
            rc = do_restore(items, g_rb_count, &all_marker, 1, interactive_mode);
        } else if (arg_count > 0) {
            const char **args = (const char **)malloc(sizeof(const char *) * (size_t)arg_count);
            if (args) {
                for (int i = 0; i < arg_count; i++) {
                    args[i] = argv[optind + i];
                }
                rc = do_restore(items, g_rb_count, args, arg_count, interactive_mode);
                free(args);
            }
        } else if (selector != NULL) {
            rc = do_restore(items, g_rb_count, &selector, 1, interactive_mode);
        } else {
            /* No arguments and --all not set: nothing to restore. */
            printf("Nothing to restore. Use --all or specify an index/tag/path.\n");
        }
    }

    for (int i = 0; i < g_rb_count; i++) {
        free(items[i].path);
        if (items[i].pItem) items[i].pItem->lpVtbl->Release(items[i].pItem);
    }
    free(items);
    CoUninitialize();
    return rc;
}
