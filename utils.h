#ifndef UTILS_H
#define UTILS_H

int delete_item(const char *path, DWORD flags, int use_recycle_bin);
char *human_size(__int64 bytes);

#endif /* UTILS_H */
