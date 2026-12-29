#ifndef WUBU_BUFFER_H
#define WUBU_BUFFER_H

#include <stddef.h>

typedef struct {
    char *data;
    size_t len;
    size_t cap;
    int failed;
} buf_t;

void buf_init(buf_t *b);
void buf_free(buf_t *b);
int buf_reserve(buf_t *b, size_t extra);
void buf_append(buf_t *b, const void *data, size_t len);
void buf_append_str(buf_t *b, const char *s);
void buf_append_char(buf_t *b, char c);
void buf_appendf(buf_t *b, const char *fmt, ...);
void buf_append_json_string(buf_t *b, const char *s);
char *buf_detach(buf_t *b, size_t *len);

#endif
