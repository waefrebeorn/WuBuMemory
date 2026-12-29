#ifndef WUBU_TRANSPORT_H
#define WUBU_TRANSPORT_H

#include <stddef.h>
#include "api.h"

typedef struct {
    int status;
    char *body;
    size_t body_len;
    char *error;
    int network_error;
} transport_response_t;

typedef struct {
    transport_response_t (*send)(void *ctx, const char *method, const char *path,
                                 const char *const *header_names,
                                 const char *const *header_values, int header_count,
                                 const char *body, size_t body_len);
    void (*destroy)(void *ctx);
    void *ctx;
} transport_t;

void transport_response_free(transport_response_t *r);
transport_t transport_memory_new(server_t *srv);
transport_t transport_http_new(const char *base_url);

#endif
