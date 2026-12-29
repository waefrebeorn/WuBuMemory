#ifndef WUBU_API_H
#define WUBU_API_H

#include <stddef.h>
#include "buffer.h"
#include "store.h"

typedef struct {
    const char *method;
    const char *target;
    const char *const *header_names;
    const char *const *header_values;
    int header_count;
    const char *body;
    size_t body_len;
} api_request_t;

typedef struct {
    int status;
    buf_t body;
    const char *content_type;
} api_response_t;

typedef struct {
    store_t *store;
} server_t;

server_t *server_new(void);
void server_free(server_t *s);
void api_response_init(api_response_t *res);
void api_response_free(api_response_t *res);
void api_handle(server_t *s, const api_request_t *req, api_response_t *res);
const char *api_header(const api_request_t *req, const char *name);

#endif
