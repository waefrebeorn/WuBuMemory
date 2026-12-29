#include "fileutil.h"
#include "strutil.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>

char *wu_read_file(const char *path, size_t *len, char **err)
{
    if (len) {
        *len = 0;
    }
    FILE *f = fopen(path, "rb");
    if (!f) {
        if (err) {
            char msg[256];
            snprintf(msg, sizeof(msg), "cannot open %s: %s", path, strerror(errno));
            *err = wu_strdup(msg);
        }
        return NULL;
    }
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        if (err) *err = wu_strdup("seek failed");
        return NULL;
    }
    long sz = ftell(f);
    if (sz < 0) {
        fclose(f);
        if (err) *err = wu_strdup("tell failed");
        return NULL;
    }
    rewind(f);
    char *data = malloc((size_t)sz + 1);
    if (!data) {
        fclose(f);
        if (err) *err = wu_strdup("out of memory");
        return NULL;
    }
    size_t got = fread(data, 1, (size_t)sz, f);
    fclose(f);
    data[got] = '\0';
    if (len) {
        *len = got;
    }
    return data;
}

int wu_write_file(const char *path, const char *data, size_t len, char **err)
{
    FILE *f = fopen(path, "wb");
    if (!f) {
        if (err) {
            char msg[256];
            snprintf(msg, sizeof(msg), "cannot write %s: %s", path, strerror(errno));
            *err = wu_strdup(msg);
        }
        return -1;
    }
    size_t put = len ? fwrite(data, 1, len, f) : 0;
    int rc = fclose(f);
    if (put != len || rc != 0) {
        if (err) *err = wu_strdup("short write");
        return -1;
    }
    return 0;
}

int wu_mkdir_p(const char *path, char **err)
{
    if (!path || !*path) {
        return 0;
    }
    char tmp[1024];
    if (strlen(path) >= sizeof(tmp)) {
        if (err) *err = wu_strdup("path too long");
        return -1;
    }
    snprintf(tmp, sizeof(tmp), "%s", path);
    size_t n = strlen(tmp);
    while (n > 1 && tmp[n - 1] == '/') {
        tmp[--n] = '\0';
    }
    for (char *p = tmp + 1; *p; p++) {
        if (*p == '/') {
            *p = '\0';
            if (mkdir(tmp, 0775) != 0 && errno != EEXIST) {
                if (err) {
                    char msg[256];
                    snprintf(msg, sizeof(msg), "mkdir %s: %s", tmp, strerror(errno));
                    *err = wu_strdup(msg);
                }
                return -1;
            }
            *p = '/';
        }
    }
    if (mkdir(tmp, 0775) != 0 && errno != EEXIST) {
        if (err) {
            char msg[256];
            snprintf(msg, sizeof(msg), "mkdir %s: %s", tmp, strerror(errno));
            *err = wu_strdup(msg);
        }
        return -1;
    }
    return 0;
}

int wu_path_join(const char *a, const char *b, char *out, size_t cap)
{
    size_t alen = strlen(a);
    int need_slash = alen > 0 && a[alen - 1] != '/';
    int n = snprintf(out, cap, "%s%s%s", a, need_slash ? "/" : "", b);
    if (n < 0 || (size_t)n >= cap) {
        return -1;
    }
    return 0;
}
