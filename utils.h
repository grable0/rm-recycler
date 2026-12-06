#ifndef UTILS_H
#define UTILS_H

/* Self-contained: these declarations use DWORD (and the __int64 keyword),
 * which require the Windows headers. Including windows.h here removes any
 * dependency on the includer having already included it first. */
#include <windows.h>

int delete_item(const char *path, DWORD flags, int use_recycle_bin);
char *human_size(__int64 bytes);

#endif /* UTILS_H */
