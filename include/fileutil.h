#ifndef WUBU_FILEUTIL_H
#define WUBU_FILEUTIL_H

#include <stddef.h>

char *wu_read_file(const char *path, size_t *len, char **err);
int wu_write_file(const char *path, const char *data, size_t len, char **err);
int wu_mkdir_p(const char *path, char **err);
int wu_path_join(const char *a, const char *b, char *out, size_t cap);

#endif
