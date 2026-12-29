#define _POSIX_C_SOURCE 200809L
#include "api.h"
#include <ctype.h>
#include <errno.h>
#include <netinet/in.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <strings.h>
#include <unistd.h>

static void usage(FILE *out)
{
    fprintf(out,
            "usage:\n"
            "  wubumemory serve [port]                 serve the public API on 127.0.0.1\n"
            "  wubumemory request METHOD PATH [BODY]   dispatch a request in-process\n"
            "  wubumemory health                       in-process health check\n");
}

static const char *status_reason(int status)
{
    switch (status) {
    case 200: return "OK";
    case 201: return "Created";
    case 204: return "No Content";
    case 400: return "Bad Request";
    case 401: return "Unauthorized";
    case 403: return "Forbidden";
    case 404: return "Not Found";
    case 405: return "Method Not Allowed";
    case 409: return "Conflict";
    case 422: return "Unprocessable Entity";
    case 429: return "Too Many Requests";
    case 500: return "Internal Server Error";
    case 501: return "Not Implemented";
    default: return "OK";
    }
}

static int dispatch(server_t *srv, const char *method, const char *target,
                    const char *body, api_response_t *res)
{
    api_request_t req;
    memset(&req, 0, sizeof(req));
    req.method = method;
    req.target = target;
    req.body = body ? body : "";
    req.body_len = body ? strlen(body) : 0;
    api_response_init(res);
    api_handle(srv, &req, res);
    return 0;
}

static int cmd_request(int argc, char **argv)
{
    if (argc < 4) {
        usage(stderr);
        return 2;
    }
    server_t *srv = server_new();
    if (!srv) {
        fprintf(stderr, "wubumemory: out of memory\n");
        return 1;
    }
    api_response_t res;
    dispatch(srv, argv[2], argv[3], argc >= 5 ? argv[4] : NULL, &res);
    if (res.body.len) {
        fwrite(res.body.data, 1, res.body.len, stdout);
        fputc('\n', stdout);
    }
    int code = res.status >= 400 ? 1 : 0;
    api_response_free(&res);
    server_free(srv);
    return code;
}

static int send_all(int fd, const char *data, size_t len)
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

static size_t find_header_value(const char *headers, const char *name, char *out, size_t cap)
{
    size_t nlen = strlen(name);
    if (cap > 0) {
        out[0] = '\0';
    }
    const char *line = headers;
    while (line && *line) {
        const char *end = strstr(line, "\r\n");
        size_t llen = end ? (size_t)(end - line) : strlen(line);
        if (llen > nlen && strncasecmp(line, name, nlen) == 0 && line[nlen] == ':') {
            const char *v = line + nlen + 1;
            while (*v == ' ' || *v == '\t') {
                v++;
            }
            size_t vlen = end ? (size_t)(end - v) : strlen(v);
            if (vlen >= cap) {
                vlen = cap - 1;
            }
            memcpy(out, v, vlen);
            out[vlen] = '\0';
            return vlen;
        }
        if (!end) {
            break;
        }
        line = end + 2;
    }
    return 0;
}

static void handle_client(server_t *srv, int fd)
{
    char header[16384];
    size_t used = 0;
    while (used + 1 < sizeof(header)) {
        ssize_t n = recv(fd, header + used, sizeof(header) - 1 - used, 0);
        if (n <= 0) {
            return;
        }
        used += (size_t)n;
        header[used] = '\0';
        if (strstr(header, "\r\n\r\n")) {
            break;
        }
    }
    char *sep = strstr(header, "\r\n\r\n");
    if (!sep) {
        return;
    }
    *sep = '\0';
    char method[16];
    char target[2048];
    if (sscanf(header, "%15s %2047s", method, target) != 2) {
        return;
    }
    char clen[32];
    find_header_value(header, "Content-Length", clen, sizeof(clen));
    size_t body_len = clen[0] ? (size_t)strtoul(clen, NULL, 10) : 0;
    size_t already = used - (size_t)(sep + 4 - header);
    char *body = malloc(body_len + 1);
    if (!body) {
        return;
    }
    size_t have = already < body_len ? already : body_len;
    if (have) {
        memcpy(body, sep + 4, have);
    }
    while (have < body_len) {
        ssize_t n = recv(fd, body + have, body_len - have, 0);
        if (n <= 0) {
            break;
        }
        have += (size_t)n;
    }
    body[have] = '\0';
    api_response_t res;
    dispatch(srv, method, target, body, &res);
    free(body);
    buf_t out;
    buf_init(&out);
    buf_appendf(&out, "HTTP/1.1 %d %s\r\n", res.status, status_reason(res.status));
    buf_appendf(&out, "Content-Type: %s\r\n", res.content_type ? res.content_type : "application/json");
    buf_appendf(&out, "Content-Length: %zu\r\n", res.body.len);
    buf_append_str(&out, "Connection: close\r\n\r\n");
    if (res.body.len) {
        buf_append(&out, res.body.data, res.body.len);
    }
    send_all(fd, out.data, out.len);
    buf_free(&out);
    api_response_free(&res);
}

static int cmd_serve(int argc, char **argv)
{
    int port = 8080;
    if (argc >= 3) {
        port = atoi(argv[2]);
    }
    if (port <= 0 || port > 65535) {
        fprintf(stderr, "wubumemory: invalid port\n");
        return 2;
    }
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) {
        perror("socket");
        return 1;
    }
    int one = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons((unsigned short)port);
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        perror("bind");
        close(fd);
        return 1;
    }
    if (listen(fd, 16) != 0) {
        perror("listen");
        close(fd);
        return 1;
    }
    signal(SIGPIPE, SIG_IGN);
    server_t *srv = server_new();
    if (!srv) {
        close(fd);
        return 1;
    }
    fprintf(stderr, "wubumemory listening on http://127.0.0.1:%d\n", port);
    for (;;) {
        int client = accept(fd, NULL, NULL);
        if (client < 0) {
            if (errno == EINTR) {
                continue;
            }
            break;
        }
        handle_client(srv, client);
        close(client);
    }
    server_free(srv);
    close(fd);
    return 0;
}

int main(int argc, char **argv)
{
    if (argc < 2 || strcmp(argv[1], "-h") == 0 || strcmp(argv[1], "--help") == 0) {
        usage(argc < 2 ? stderr : stdout);
        return argc < 2 ? 2 : 0;
    }
    if (strcmp(argv[1], "serve") == 0) {
        return cmd_serve(argc, argv);
    }
    if (strcmp(argv[1], "request") == 0) {
        return cmd_request(argc, argv);
    }
    if (strcmp(argv[1], "health") == 0) {
        char *args[5] = {"wubumemory", "request", "GET", "/health", NULL};
        return cmd_request(5, args);
    }
    usage(stderr);
    return 2;
}
