#define _POSIX_C_SOURCE 200809L
#include "transport.h"
#include "strutil.h"
#include <errno.h>
#include <netdb.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/types.h>
#include <unistd.h>

void transport_response_free(transport_response_t *r)
{
    if (!r) {
        return;
    }
    free(r->body);
    free(r->error);
    r->body = NULL;
    r->error = NULL;
    r->body_len = 0;
    r->status = 0;
}

typedef struct {
    server_t *srv;
} mem_ctx_t;

static transport_response_t mem_send(void *ctx, const char *method, const char *path,
                                     const char *const *header_names,
                                     const char *const *header_values, int header_count,
                                     const char *body, size_t body_len)
{
    mem_ctx_t *m = ctx;
    transport_response_t out;
    memset(&out, 0, sizeof(out));
    api_request_t req;
    memset(&req, 0, sizeof(req));
    req.method = method;
    req.target = path;
    req.header_names = header_names;
    req.header_values = header_values;
    req.header_count = header_count;
    req.body = body;
    req.body_len = body_len;
    api_response_t res;
    api_response_init(&res);
    api_handle(m->srv, &req, &res);
    out.status = res.status;
    out.body_len = res.body.len;
    out.body = malloc(res.body.len + 1);
    if (out.body) {
        if (res.body.len) {
            memcpy(out.body, res.body.data, res.body.len);
        }
        out.body[res.body.len] = '\0';
    } else {
        out.body_len = 0;
        out.error = wu_strdup("out of memory");
    }
    api_response_free(&res);
    return out;
}

static void mem_destroy(void *ctx)
{
    free(ctx);
}

transport_t transport_memory_new(server_t *srv)
{
    transport_t t;
    memset(&t, 0, sizeof(t));
    mem_ctx_t *ctx = calloc(1, sizeof(*ctx));
    if (ctx) {
        ctx->srv = srv;
    }
    t.send = mem_send;
    t.destroy = mem_destroy;
    t.ctx = ctx;
    return t;
}

typedef struct {
    char host[256];
    char port[16];
} http_ctx_t;

static int write_all(int fd, const char *data, size_t len)
{
    size_t sent = 0;
    while (sent < len) {
        ssize_t n = send(fd, data + sent, len - sent, 0);
        if (n <= 0) {
            return -1;
        }
        sent += (size_t)n;
    }
    return 0;
}

static transport_response_t http_send(void *ctx, const char *method, const char *path,
                                      const char *const *header_names,
                                      const char *const *header_values, int header_count,
                                      const char *body, size_t body_len)
{
    http_ctx_t *h = ctx;
    transport_response_t out;
    memset(&out, 0, sizeof(out));

    buf_t req;
    buf_init(&req);
    buf_appendf(&req, "%s %s HTTP/1.1\r\n", method, path);
    buf_appendf(&req, "Host: %s:%s\r\n", h->host, h->port);
    buf_append_str(&req, "Connection: close\r\n");
    int has_ct = 0;
    int has_accept = 0;
    for (int i = 0; i < header_count; i++) {
        if (wu_str_eq_nocase(header_names[i], "content-type")) has_ct = 1;
        if (wu_str_eq_nocase(header_names[i], "accept")) has_accept = 1;
        buf_appendf(&req, "%s: %s\r\n", header_names[i], header_values[i]);
    }
    if (!has_ct) {
        buf_append_str(&req, "Content-Type: application/json\r\n");
    }
    if (!has_accept) {
        buf_append_str(&req, "Accept: application/json\r\n");
    }
    buf_appendf(&req, "Content-Length: %zu\r\n\r\n", body_len);
    if (body && body_len) {
        buf_append(&req, body, body_len);
    }

    struct addrinfo hints;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    struct addrinfo *res = NULL;
    int gai = getaddrinfo(h->host, h->port, &hints, &res);
    if (gai != 0) {
        out.error = wu_strdup(gai_strerror(gai));
        buf_free(&req);
        return out;
    }
    int fd = -1;
    for (struct addrinfo *ai = res; ai; ai = ai->ai_next) {
        fd = socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
        if (fd < 0) {
            continue;
        }
        struct timeval tv = {5, 0};
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
        setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
        if (connect(fd, ai->ai_addr, ai->ai_addrlen) == 0) {
            break;
        }
        close(fd);
        fd = -1;
    }
    freeaddrinfo(res);
    if (fd < 0) {
        out.error = wu_strdup("connect failed");
        out.network_error = 1;
        buf_free(&req);
        return out;
    }
    if (write_all(fd, req.data, req.len) != 0) {
        out.error = wu_strdup("send failed");
        out.network_error = 1;
        close(fd);
        buf_free(&req);
        return out;
    }
    buf_free(&req);

    buf_t raw;
    buf_init(&raw);
    char chunk[4096];
    for (;;) {
        ssize_t n = recv(fd, chunk, sizeof(chunk), 0);
        if (n > 0) {
            buf_append(&raw, chunk, (size_t)n);
        } else if (n == 0) {
            break;
        } else {
            if (errno == EINTR) {
                continue;
            }
            break;
        }
    }
    close(fd);
    if (raw.len == 0) {
        out.error = wu_strdup("empty response");
        out.network_error = 1;
        buf_free(&raw);
        return out;
    }
    char *sep = NULL;
    for (size_t i = 0; i + 3 < raw.len; i++) {
        if (raw.data[i] == '\r' && raw.data[i + 1] == '\n' &&
            raw.data[i + 2] == '\r' && raw.data[i + 3] == '\n') {
            sep = raw.data + i;
            break;
        }
    }
    if (!sep) {
        out.error = wu_strdup("malformed HTTP response");
        out.network_error = 0;
        buf_free(&raw);
        return out;
    }
    sep[0] = '\0';
    int code = 0;
    if (sscanf(raw.data, "HTTP/%*s %d", &code) != 1) {
        out.error = wu_strdup("malformed HTTP status line");
        out.network_error = 0;
        buf_free(&raw);
        return out;
    }
    out.status = code;
    size_t body_off = (size_t)(sep - raw.data) + 4;
    size_t blen = raw.len - body_off;
    out.body = malloc(blen + 1);
    if (out.body) {
        memcpy(out.body, raw.data + body_off, blen);
        out.body[blen] = '\0';
        out.body_len = blen;
    }
    buf_free(&raw);
    return out;
}

static void http_destroy(void *ctx)
{
    free(ctx);
}

transport_t transport_http_new(const char *base_url)
{
    transport_t t;
    memset(&t, 0, sizeof(t));
    http_ctx_t *ctx = calloc(1, sizeof(*ctx));
    if (!ctx) {
        return t;
    }
    snprintf(ctx->host, sizeof(ctx->host), "127.0.0.1");
    snprintf(ctx->port, sizeof(ctx->port), "80");
    if (base_url && *base_url) {
        const char *p = base_url;
        if (strncmp(p, "http://", 7) == 0) {
            p += 7;
        } else if (strncmp(p, "https://", 8) == 0) {
            p += 8;
        }
        const char *slash = strchr(p, '/');
        size_t hostlen = slash ? (size_t)(slash - p) : strlen(p);
        const char *colon = memchr(p, ':', hostlen);
        char hostbuf[256];
        char portbuf[16];
        if (colon) {
            size_t hl = (size_t)(colon - p);
            if (hl >= sizeof(hostbuf)) hl = sizeof(hostbuf) - 1;
            memcpy(hostbuf, p, hl);
            hostbuf[hl] = '\0';
            snprintf(portbuf, sizeof(portbuf), "%.*s",
                     (int)(hostlen - hl - 1), colon + 1);
        } else {
            size_t hl = hostlen < sizeof(hostbuf) - 1 ? hostlen : sizeof(hostbuf) - 1;
            memcpy(hostbuf, p, hl);
            hostbuf[hl] = '\0';
            snprintf(portbuf, sizeof(portbuf), "80");
        }
        snprintf(ctx->host, sizeof(ctx->host), "%s", hostbuf[0] ? hostbuf : "127.0.0.1");
        snprintf(ctx->port, sizeof(ctx->port), "%s", portbuf);
    }
    t.send = http_send;
    t.destroy = http_destroy;
    t.ctx = ctx;
    return t;
}
