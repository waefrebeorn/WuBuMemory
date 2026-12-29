#define _GNU_SOURCE
#include "api.h"
#include "engine.h"
#include "engine_internal.h"
#include "sha256.h"
#include "strutil.h"
#include "validate.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_SEGMENTS 10

typedef struct {
    char *name;
    char *value;
} kv_t;

server_t *server_new(void)
{
    server_t *s = calloc(1, sizeof(*s));
    if (!s) {
        return NULL;
    }
    s->store = store_new();
    if (!s->store) {
        free(s);
        return NULL;
    }
    return s;
}

void server_free(server_t *s)
{
    if (!s) {
        return;
    }
    store_free(s->store);
    free(s);
}

void api_response_init(api_response_t *res)
{
    res->status = 200;
    buf_init(&res->body);
    res->content_type = "application/json";
}

void api_response_free(api_response_t *res)
{
    buf_free(&res->body);
}

const char *api_header(const api_request_t *req, const char *name)
{
    for (int i = 0; i < req->header_count; i++) {
        if (wu_str_eq_nocase(req->header_names[i], name)) {
            return req->header_values[i];
        }
    }
    return NULL;
}

static void respond_json(api_response_t *res, int status, json_value *body)
{
    res->status = status;
    res->content_type = "application/json";
    size_t len = 0;
    char *text = json_to_string(body, &len);
    buf_free(&res->body);
    buf_init(&res->body);
    if (text) {
        buf_append(&res->body, text, len);
        free(text);
    }
    json_free(body);
}

static void respond_error(api_response_t *res, int status, const char *code, const char *message)
{
    respond_json(res, status, engine_error(status, code, message));
}

static int parse_query(const char *query, kv_t **out, size_t *count)
{
    *out = NULL;
    *count = 0;
    if (!query || !*query) {
        return 0;
    }
    const char *p = query;
    size_t cap = 0;
    while (*p) {
        const char *amp = strchr(p, '&');
        size_t part_len = amp ? (size_t)(amp - p) : strlen(p);
        if (part_len > 0) {
            char *part = wu_strndup(p, part_len);
            if (!part) {
                return -1;
            }
            char *eq = strchr(part, '=');
            char *raw_name = part;
            char *raw_val = "";
            if (eq) {
                *eq = '\0';
                raw_val = eq + 1;
            }
            for (char *c = raw_val; *c; c++) {
                if (*c == '+') *c = ' ';
            }
            char *name = wu_url_decode(raw_name, strlen(raw_name));
            char *val = wu_url_decode(raw_val, strlen(raw_val));
            free(part);
            if (!name || !val) {
                free(name);
                free(val);
                for (size_t i = 0; i < *count; i++) {
                    free((*out)[i].name);
                    free((*out)[i].value);
                }
                free(*out);
                *out = NULL;
                *count = 0;
                return -1;
            }
            if (*count == cap) {
                size_t ncap = cap ? cap * 2 : 8;
                kv_t *list = realloc(*out, ncap * sizeof(*list));
                if (!list) {
                    free(name);
                    free(val);
                    return -1;
                }
                *out = list;
                cap = ncap;
            }
            (*out)[*count].name = name;
            (*out)[*count].value = val;
            (*count)++;
        }
        if (!amp) {
            break;
        }
        p = amp + 1;
    }
    return 0;
}

static const char *query_get(kv_t *params, size_t count, const char *name)
{
    for (size_t i = 0; i < count; i++) {
        if (strcmp(params[i].name, name) == 0) {
            return params[i].value;
        }
    }
    return NULL;
}

static void query_free(kv_t *params, size_t count)
{
    for (size_t i = 0; i < count; i++) {
        free(params[i].name);
        free(params[i].value);
    }
    free(params);
}

static int parse_target(const char *target, char **path_out, char **query_out,
                        char *segments[MAX_SEGMENTS], int *seg_count,
                        char **err)
{
    *err = NULL;
    *path_out = NULL;
    *query_out = NULL;
    *seg_count = 0;
    if (!target || target[0] != '/') {
        *err = wu_strdup("invalid request target");
        return -1;
    }
    const char *q = strchr(target, '?');
    size_t plen = q ? (size_t)(q - target) : strlen(target);
    char *path = wu_strndup(target, plen);
    if (!path) {
        *err = wu_strdup("out of memory");
        return -1;
    }
    *query_out = q ? wu_strdup(q + 1) : wu_strdup("");
    const char *p = path;
    while (*p == '/') p++;
    while (*p && *seg_count < MAX_SEGMENTS) {
        const char *slash = strchr(p, '/');
        size_t n = slash ? (size_t)(slash - p) : strlen(p);
        if (n > 0) {
            char *dec = wu_url_decode(p, n);
            if (!dec) {
                free(path);
                free(*query_out);
                *query_out = NULL;
                *err = wu_strdup("invalid percent-encoding in path");
                return -1;
            }
            segments[*seg_count] = dec;
            (*seg_count)++;
        }
        if (!slash) break;
        p = slash + 1;
    }
    *path_out = path;
    return 0;
}

static void free_segments(char *segments[MAX_SEGMENTS], int count)
{
    for (int i = 0; i < count; i++) {
        free(segments[i]);
    }
}

static json_value *parse_body_object(const api_request_t *req, char **err)
{
    if (!req->body || req->body_len == 0) {
        return json_new_object();
    }
    char *perr = NULL;
    json_value *v = json_parse(req->body, req->body_len, &perr);
    if (!v) {
        if (err) {
            *err = perr;
        } else {
            free(perr);
        }
        return NULL;
    }
    if (v->type != JSON_OBJECT) {
        json_free(v);
        if (err) {
            *err = wu_strdup("request body must be a JSON object");
        }
        return NULL;
    }
    return v;
}

static void handle_document_create(server_t *s, const char *ns, const api_request_t *req,
                                   api_response_t *res, const char *file_name, int is_file)
{
    char *err = NULL;
    json_value *body = parse_body_object(req, &err);
    if (!body) {
        respond_error(res, 400, "invalid_json", err ? err : "invalid JSON");
        free(err);
        return;
    }
    int status = 0;
    char *eerr = NULL;
    json_value *out = engine_ingest_document(s->store, ns, body, file_name, is_file, &status, &eerr);
    free(eerr);
    json_free(body);
    respond_json(res, status, out);
}

static json_value *build_pagination(size_t total, size_t offset, size_t limit)
{
    json_value *p = json_new_object();
    size_t emitted = total > offset ? (total - offset < limit ? total - offset : limit) : 0;
    int has_more = offset + emitted < total;
    int total_pages = (int)((total + limit - 1) / limit);
    json_obj_set(p, "page", json_new_number((double)(offset / limit + 1)));
    json_obj_set(p, "limit", json_new_number((double)limit));
    json_obj_set(p, "total", json_new_number((double)total));
    json_obj_set(p, "totalPages", json_new_number((double)total_pages));
    json_obj_set(p, "hasMore", json_new_bool(has_more));
    if (has_more) {
        char next[32];
        snprintf(next, sizeof(next), "%zu", offset + emitted);
        json_obj_set(p, "nextCursor", json_new_string(next));
    } else {
        json_obj_set(p, "nextCursor", json_new_null());
    }
    return p;
}

static json_value *connector_json(const connector_t *c)
{
    json_value *o = json_new_object();
    json_obj_set(o, "id", json_new_string(c->id));
    json_obj_set(o, "provider", json_new_string(c->provider));
    json_obj_set(o, "authorization", json_new_string(c->authorization ? c->authorization : "pending"));
    json_obj_set(o, "namespace", json_new_string(c->namespace_name));
    json_obj_set(o, "account", c->account ? json_clone(c->account) : json_new_object());
    json_obj_set(o, "capabilities", c->capabilities ? json_clone(c->capabilities) : json_new_object());
    json_obj_set(o, "config", c->config ? json_clone(c->config) : json_new_object());
    json_obj_set(o, "selection", c->selection ? json_clone(c->selection) : json_new_object());
    json_obj_set(o, "documentLimit", json_new_number((double)c->document_limit));
    json_obj_set(o, "documentCount", json_new_number((double)c->document_count));
    json_obj_set(o, "latestRun", c->latest_run ? json_clone(c->latest_run) : json_new_null());
    json_obj_set(o, "system", engine_system_json(c->created_at, c->updated_at));
    json_value *syncs = json_new_array();
    json_obj_set(o, "syncs", syncs);
    json_obj_set(o, "picker", json_new_null());
    return o;
}

static char *new_connector_id(store_t *st, const char *ns, const char *provider, size_t index)
{
    char seed[256];
    snprintf(seed, sizeof(seed), "%s|%s|%zu|%s", ns, provider, index, st->created_at);
    char hex[65];
    sha256_hex(seed, strlen(seed), hex);
    char *out = malloc(32);
    if (out) {
        snprintf(out, 32, "conn_%.16s", hex);
    }
    return out;
}

static void handle_file_upload(server_t *s, const char *ns, const char *explicit_id,
                               const api_request_t *req, api_response_t *res, int is_patch)
{
    const char *ct = api_header(req, "content-type");
    json_value *body = NULL;
    char *filename = NULL;
    if (ct && strstr(ct, "multipart/form-data") && req->body && req->body_len) {
        const char *bnd = strstr(ct, "boundary=");
        if (!bnd) {
            respond_error(res, 400, "invalid_multipart", "missing multipart boundary");
            return;
        }
        bnd += 9;
        char boundary[128];
        size_t bi = 0;
        while (*bnd && *bnd != ';' && *bnd != ' ' && bi + 1 < sizeof(boundary)) {
            boundary[bi++] = *bnd++;
        }
        boundary[bi] = '\0';
        body = json_new_object();
        char marker[140];
        snprintf(marker, sizeof(marker), "--%s", boundary);
        size_t mlen = strlen(marker);
        const char *p = req->body;
        const char *end = req->body + req->body_len;
        while (p < end) {
            const char *hit = memmem(p, (size_t)(end - p), marker, mlen);
            if (!hit) break;
            const char *part = hit + mlen;
            const char *next = memmem(part, (size_t)(end - part), marker, mlen);
            if (!next) break;
            const char *hdr_end = memmem(part, (size_t)(next - part), "\r\n\r\n", 4);
            if (hdr_end) {
                const char *content = hdr_end + 4;
                size_t clen = (size_t)(next - content);
                if (clen >= 2 && content[clen - 2] == '\r' && content[clen - 1] == '\n') {
                    clen -= 2;
                }
                char *headers = wu_strndup(part, (size_t)(hdr_end - part));
                if (headers) {
                    const char *disp = strstr(headers, "Content-Disposition:");
                    char *name = NULL;
                    char *fname = NULL;
                    if (disp) {
                        const char *np = strstr(disp, "name=\"");
                        if (np) {
                            np += 6;
                            const char *ne = strchr(np, '"');
                            if (ne) name = wu_strndup(np, (size_t)(ne - np));
                        }
                        const char *fp = strstr(disp, "filename=\"");
                        if (fp) {
                            fp += 10;
                            const char *fe = strchr(fp, '"');
                            if (fe) fname = wu_strndup(fp, (size_t)(fe - fp));
                        }
                    }
                    if (fname) {
                        free(filename);
                        filename = fname;
                        fname = NULL;
                    }
                    if (name && strcmp(name, "file") == 0) {
                        json_obj_set(body, "content", json_new_string_len(content, clen));
                    } else if (name && strcmp(name, "metadata") == 0) {
                        char *perr = NULL;
                        json_value *meta = json_parse(content, clen, &perr);
                        free(perr);
                        if (meta && meta->type == JSON_OBJECT) {
                            json_obj_set(body, "metadata", meta);
                        } else {
                            json_free(meta);
                        }
                    } else if (name) {
                        json_obj_set(body, name, json_new_string_len(content, clen));
                    }
                    free(name);
                    free(fname);
                    free(headers);
                }
            }
            p = next + mlen;
        }
    } else {
        char *err = NULL;
        body = parse_body_object(req, &err);
        if (!body) {
            respond_error(res, 400, "invalid_json", err ? err : "invalid JSON");
            free(err);
            return;
        }
        const char *fn = json_obj_get_str(body, "filename", NULL);
        if (fn) {
            filename = wu_strdup(fn);
        }
    }
    if (!body) {
        respond_error(res, 400, "invalid_request", "no file content provided");
        free(filename);
        return;
    }
    const char *xf = api_header(req, "x-filename");
    if (xf && *xf) {
        free(filename);
        filename = wu_strdup(xf);
    }
    const char *content = json_obj_get_str(body, "content", NULL);
    if (!content) {
        respond_error(res, 422, "invalid_request", "missing file content");
        json_free(body);
        free(filename);
        return;
    }
    if (explicit_id) {
        int status = 0;
        char *eerr = NULL;
        json_value *out = engine_file_update(s->store, ns, explicit_id, content, filename, &status, &eerr);
        free(eerr);
        json_free(body);
        free(filename);
        respond_json(res, status, out);
        return;
    }
    (void)is_patch;
    int status = 0;
    char *eerr = NULL;
    json_value *out = engine_ingest_document(s->store, ns, body, filename, 1, &status, &eerr);
    free(eerr);
    json_free(body);
    free(filename);
    respond_json(res, status, out);
}

static void handle_delete_namespace(server_t *s, const char *ns_name, kv_t *params, size_t nparams,
                                    api_response_t *res)
{
    store_t *st = s->store;
    namespace_t *ns = store_find_ns(st, ns_name);
    if (!ns) {
        respond_error(res, 404, "not_found", "namespace not found");
        return;
    }
    const char *move_to = query_get(params, nparams, "moveTo");
    if (move_to && *move_to && strcmp(move_to, ns_name) != 0) {
        namespace_t *dst = store_get_or_create_ns(st, move_to);
        if (!dst) {
            respond_error(res, 500, "internal_error", "unable to create target namespace");
            return;
        }
        for (size_t i = 0; i < ns->document_len; i++) {
            document_t *src = &ns->documents[i];
            document_t *copy = ns_append_doc(dst);
            if (!copy) continue;
            copy->id = wu_strdup(src->id);
            copy->title = wu_strdup(src->title);
            copy->type = wu_strdup(src->type);
            copy->content = wu_strdup(src->content);
            copy->summary = wu_strdup(src->summary);
            copy->task_type = wu_strdup(src->task_type);
            copy->dreaming = wu_strdup(src->dreaming);
            copy->status = wu_strdup(src->status);
            copy->dreaming_status = wu_strdup(src->dreaming_status);
            copy->group = wu_strdup(src->group);
            copy->date = wu_strdup(src->date);
            copy->supporting_context = wu_strdup(src->supporting_context);
            copy->metadata = src->metadata ? json_clone(src->metadata) : json_new_object();
            copy->created_at = wu_strdup(src->created_at);
            copy->updated_at = wu_strdup(src->updated_at);
            copy->version = src->version;
            for (size_t h = 0; h < src->history_len; h++) {
                doc_add_history(copy, src->history[h].content, src->history[h].created_at,
                                src->history[h].version);
            }
            for (size_t c = 0; c < src->chunk_len; c++) {
                chunk_t *cs = &src->chunks[c];
                chunk_t nc;
                memset(&nc, 0, sizeof(nc));
                nc.id = wu_strdup(cs->id);
                nc.document_id = wu_strdup(cs->document_id);
                nc.content = wu_strdup(cs->content);
                nc.index = cs->index;
                nc.created_at = wu_strdup(cs->created_at);
                nc.metadata = cs->metadata ? json_clone(cs->metadata) : json_new_object();
                if (copy->chunk_len == copy->chunk_cap) {
                    size_t ncap = copy->chunk_cap ? copy->chunk_cap * 2 : 4;
                    chunk_t *list = realloc(copy->chunks, ncap * sizeof(*list));
                    if (!list) break;
                    copy->chunks = list;
                    copy->chunk_cap = ncap;
                }
                copy->chunks[copy->chunk_len++] = nc;
            }
        }
        for (size_t i = 0; i < ns->memory_len; i++) {
            memory_t *src = &ns->memories[i];
            memory_t *copy = ns_append_mem(dst);
            if (!copy) continue;
            copy->id = wu_strdup(src->id);
            copy->document_id = wu_strdup(src->document_id);
            copy->memory = wu_strdup(src->memory);
            copy->metadata = src->metadata ? json_clone(src->metadata) : json_new_object();
            copy->is_static = src->is_static;
            copy->is_inference = src->is_inference;
            copy->is_latest = src->is_latest;
            copy->is_forgotten = src->is_forgotten;
            copy->version = src->version;
            copy->relation = src->relation ? wu_strdup(src->relation) : NULL;
            copy->parent_id = src->parent_id ? wu_strdup(src->parent_id) : NULL;
            copy->similarity = src->similarity;
            copy->created_at = wu_strdup(src->created_at);
            copy->updated_at = wu_strdup(src->updated_at);
        }
        char op_seed[256];
        snprintf(op_seed, sizeof(op_seed), "%s->%s:%zu", ns_name, move_to, ns->document_len);
        char hex[65];
        sha256_hex(op_seed, strlen(op_seed), hex);
        char opid[40];
        snprintf(opid, sizeof(opid), "op_%.16s", hex);
        store_remove_ns(st, ns_name);
        json_value *out = json_new_object();
        json_obj_set(out, "status", json_new_string("moved"));
        json_obj_set(out, "operationId", json_new_string(opid));
        json_obj_set(out, "namespace", json_new_string(ns_name));
        json_obj_set(out, "moveTo", json_new_string(move_to));
        respond_json(res, 200, out);
        return;
    }
    size_t docs = ns->document_len;
    size_t mems = ns->memory_len;
    store_remove_ns(st, ns_name);
    json_value *out = json_new_object();
    json_obj_set(out, "status", json_new_string("deleted"));
    json_obj_set(out, "namespace", json_new_string(ns_name));
    json_obj_set(out, "deletedDocumentsCount", json_new_number((double)docs));
    json_obj_set(out, "deletedMemoriesCount", json_new_number((double)mems));
    respond_json(res, 200, out);
}

static void handle_list_namespaces(server_t *s, kv_t *params, size_t nparams, api_response_t *res)
{
    int limit = 20, page = 1;
    if (engine_parse_int(query_get(params, nparams, "limit"), 20, 1, 100, &limit) != 0 ||
        engine_parse_int(query_get(params, nparams, "page"), 1, 1, 1000000, &page) != 0) {
        respond_error(res, 400, "invalid_request", "invalid pagination");
        return;
    }
    const char *q = query_get(params, nparams, "q");
    size_t total = 0;
    for (size_t i = 0; i < s->store->len; i++) {
        if (!q || !*q || wu_contains_nocase(s->store->namespaces[i].name, q)) {
            total++;
        }
    }
    size_t offset = (size_t)(page - 1) * (size_t)limit;
    json_value *arr = json_new_array();
    size_t seen = 0;
    for (size_t i = 0; i < s->store->len; i++) {
        namespace_t *ns = &s->store->namespaces[i];
        if (q && *q && !wu_contains_nocase(ns->name, q)) {
            continue;
        }
        if (seen >= offset && seen < offset + (size_t)limit) {
            json_value *o = json_new_object();
            json_obj_set(o, "name", json_new_string(ns->name));
            json_obj_set(o, "supportingContext", json_new_string(ns->supporting_context ? ns->supporting_context : ""));
            json_obj_set(o, "system", engine_system_json(ns->created_at, ns->updated_at));
            json_obj_set(o, "documentCount", json_new_number((double)ns->document_len));
            json_obj_set(o, "memoryCount", json_new_number((double)ns->memory_len));
            json_array_push(arr, o);
        }
        seen++;
    }
    json_value *out = json_new_object();
    json_obj_set(out, "namespaces", arr);
    json_obj_set(out, "pagination", build_pagination(total, offset, (size_t)limit));
    respond_json(res, 200, out);
}

static void handle_connectors_global(server_t *s, kv_t *params, size_t nparams, api_response_t *res)
{
    int limit = 20, page = 1;
    if (engine_parse_int(query_get(params, nparams, "limit"), 20, 1, 100, &limit) != 0 ||
        engine_parse_int(query_get(params, nparams, "page"), 1, 1, 1000000, &page) != 0) {
        respond_error(res, 400, "invalid_request", "invalid pagination");
        return;
    }
    const char *provider = query_get(params, nparams, "provider");
    size_t total = 0;
    for (size_t i = 0; i < s->store->len; i++) {
        namespace_t *ns = &s->store->namespaces[i];
        for (size_t j = 0; j < ns->connector_len; j++) {
            if (!provider || strcmp(ns->connectors[j].provider, provider) == 0) {
                total++;
            }
        }
    }
    size_t offset = (size_t)(page - 1) * (size_t)limit;
    json_value *arr = json_new_array();
    size_t seen = 0;
    for (size_t i = 0; i < s->store->len; i++) {
        namespace_t *ns = &s->store->namespaces[i];
        for (size_t j = 0; j < ns->connector_len; j++) {
            connector_t *c = &ns->connectors[j];
            if (provider && strcmp(c->provider, provider) != 0) {
                continue;
            }
            if (seen >= offset && seen < offset + (size_t)limit) {
                json_array_push(arr, connector_json(c));
            }
            seen++;
        }
    }
    json_value *out = json_new_object();
    json_obj_set(out, "connectors", arr);
    json_obj_set(out, "pagination", build_pagination(total, offset, (size_t)limit));
    respond_json(res, 200, out);
}

static void handle_route(server_t *s, char **seg, int nseg, kv_t *params, size_t nparams,
                         const api_request_t *req, api_response_t *res)
{
    const char *method = req->method;
    store_t *st = s->store;

    if (nseg == 1 && strcmp(seg[0], "health") == 0 && strcmp(method, "GET") == 0) {
        json_value *o = json_new_object();
        json_obj_set(o, "status", json_new_string("ok"));
        json_obj_set(o, "service", json_new_string("wubumemory"));
        json_obj_set(o, "namespaceCount", json_new_number((double)st->len));
        respond_json(res, 200, o);
        return;
    }
    if (nseg == 1 && strcmp(seg[0], "feedback") == 0 && strcmp(method, "POST") == 0) {
        char *err = NULL;
        json_value *body = parse_body_object(req, &err);
        if (!body) {
            respond_error(res, 400, "invalid_json", err ? err : "invalid JSON");
            free(err);
            return;
        }
        char *verr = NULL;
        int ok = validate_feedback(body, &verr) == 0;
        json_free(body);
        if (!ok) {
            respond_error(res, 422, "invalid_request", verr ? verr : "invalid request");
            free(verr);
            return;
        }
        free(verr);
        respond_error(res, 501, "not_implemented",
                      "feedback endpoint is deliberately not implemented in this clean-room service");
        return;
    }
    if (nseg == 1 && strcmp(seg[0], "namespaces") == 0 && strcmp(method, "GET") == 0) {
        handle_list_namespaces(s, params, nparams, res);
        return;
    }
    if (nseg == 1 && strcmp(seg[0], "ns") == 0 && strcmp(method, "GET") == 0) {
        handle_list_namespaces(s, params, nparams, res);
        return;
    }
    if (nseg == 1 && strcmp(seg[0], "connectors") == 0 && strcmp(method, "GET") == 0) {
        handle_connectors_global(s, params, nparams, res);
        return;
    }
    if (nseg == 1 && strcmp(seg[0], "organization") == 0) {
        if (strcmp(method, "GET") == 0) {
            json_value *o = json_new_object();
            json_obj_set(o, "organizationalContext", json_new_string(st->organizational_context ? st->organizational_context : ""));
            json_obj_set(o, "namespaceCount", json_new_number((double)st->len));
            respond_json(res, 200, o);
            return;
        }
        if (strcmp(method, "PATCH") == 0) {
            char *err = NULL;
            json_value *body = parse_body_object(req, &err);
            if (!body) {
                respond_error(res, 400, "invalid_json", err ? err : "invalid JSON");
                free(err);
                return;
            }
            char *verr = NULL;
            if (validate_organization_patch(body, &verr) != 0) {
                json_free(body);
                respond_error(res, 422, "invalid_request", verr ? verr : "invalid request");
                free(verr);
                return;
            }
            free(st->organizational_context);
            st->organizational_context = wu_strdup(json_obj_get_str(body, "organizationalContext", ""));
            json_free(body);
            json_value *o = json_new_object();
            json_obj_set(o, "organizationalContext", json_new_string(st->organizational_context));
            json_obj_set(o, "namespaceCount", json_new_number((double)st->len));
            respond_json(res, 200, o);
            return;
        }
    }
    if (nseg == 2 && strcmp(seg[0], "organization") == 0 && strcmp(seg[1], "connector-credentials") == 0) {
        if (strcmp(method, "GET") == 0) {
            respond_json(res, 200, json_clone(st->connector_credentials));
            return;
        }
        if (strcmp(method, "PATCH") == 0) {
            char *err = NULL;
            json_value *body = parse_body_object(req, &err);
            if (!body) {
                respond_error(res, 400, "invalid_json", err ? err : "invalid JSON");
                free(err);
                return;
            }
            static const char *const allowed[] = {"google-drive", "notion", "onedrive", "github"};
            char *verr = NULL;
            if (validate_object_fields(body, allowed, 4, NULL, 0, &verr) != 0) {
                json_free(body);
                respond_error(res, 422, "invalid_request", verr ? verr : "invalid request");
                free(verr);
                return;
            }
            for (size_t i = 0; i < body->u.object.len; i++) {
                json_obj_set(st->connector_credentials, body->u.object.members[i].key,
                             json_clone(body->u.object.members[i].value));
            }
            json_free(body);
            respond_json(res, 200, json_clone(st->connector_credentials));
            return;
        }
    }
    if (nseg >= 2 && strcmp(seg[0], "ns") == 0) {
        const char *ns_name = seg[1];
        if (nseg == 2) {
            namespace_t *ns = store_find_ns(st, ns_name);
            if (strcmp(method, "GET") == 0) {
                if (!ns) {
                    respond_error(res, 404, "not_found", "namespace not found");
                    return;
                }
                json_value *o = json_new_object();
                json_obj_set(o, "namespace", json_new_string(ns->name));
                json_obj_set(o, "supportingContext", json_new_string(ns->supporting_context ? ns->supporting_context : ""));
                json_obj_set(o, "system", engine_system_json(ns->created_at, ns->updated_at));
                respond_json(res, 200, o);
                return;
            }
            if (strcmp(method, "PATCH") == 0) {
                if (!ns) {
                    respond_error(res, 404, "not_found", "namespace not found");
                    return;
                }
                char *err = NULL;
                json_value *body = parse_body_object(req, &err);
                if (!body) {
                    respond_error(res, 400, "invalid_json", err ? err : "invalid JSON");
                    free(err);
                    return;
                }
                static const char *const allowed[] = {"supportingContext"};
                static const char *const required[] = {"supportingContext"};
                char *verr = NULL;
                if (validate_object_fields(body, allowed, 1, required, 1, &verr) != 0 ||
                    json_obj_get(body, "supportingContext")->type != JSON_STRING) {
                    json_free(body);
                    respond_error(res, 422, "invalid_request", verr ? verr : "supportingContext must be a string");
                    free(verr);
                    return;
                }
                free(ns->supporting_context);
                ns->supporting_context = wu_strdup(json_obj_get_str(body, "supportingContext", ""));
                ns_touch(ns, st);
                json_free(body);
                json_value *o = json_new_object();
                json_obj_set(o, "namespace", json_new_string(ns->name));
                json_obj_set(o, "supportingContext", json_new_string(ns->supporting_context));
                json_obj_set(o, "system", engine_system_json(ns->created_at, ns->updated_at));
                respond_json(res, 200, o);
                return;
            }
            if (strcmp(method, "DELETE") == 0) {
                handle_delete_namespace(s, ns_name, params, nparams, res);
                return;
            }
        }
        if (nseg == 3 && strcmp(seg[2], "document") == 0) {
            if (strcmp(method, "POST") == 0) {
                handle_document_create(s, ns_name, req, res, NULL, 0);
                return;
            }
            if (strcmp(method, "DELETE") == 0) {
                char *err = NULL;
                json_value *body = parse_body_object(req, &err);
                if (!body) {
                    respond_error(res, 400, "invalid_json", err ? err : "invalid JSON");
                    free(err);
                    return;
                }
                int status = 0;
                char *eerr = NULL;
                json_value *out = engine_delete_documents(st, ns_name, body, &status, &eerr);
                free(eerr);
                json_free(body);
                respond_json(res, status, out);
                return;
            }
        }
        if (nseg == 4 && strcmp(seg[2], "document") == 0 && strcmp(seg[3], "batch") == 0 &&
            strcmp(method, "POST") == 0) {
            char *err = NULL;
            json_value *body = parse_body_object(req, &err);
            if (!body) {
                respond_error(res, 400, "invalid_json", err ? err : "invalid JSON");
                free(err);
                return;
            }
            int status = 0;
            char *eerr = NULL;
            json_value *out = engine_ingest_batch(st, ns_name, body, &status, &eerr);
            free(eerr);
            json_free(body);
            respond_json(res, status, out);
            return;
        }
        if (nseg == 4 && strcmp(seg[2], "document") == 0 && strcmp(seg[3], "file") == 0 &&
            strcmp(method, "POST") == 0) {
            handle_file_upload(s, ns_name, NULL, req, res, 0);
            return;
        }
        if (nseg == 4 && strcmp(seg[2], "document") == 0) {
            const char *id = seg[3];
            if (strcmp(method, "GET") == 0) {
                int status = 0;
                char *eerr = NULL;
                json_value *out = engine_get_document(st, ns_name, id,
                                                      query_get(params, nparams, "include"),
                                                      &status, &eerr);
                free(eerr);
                respond_json(res, status, out);
                return;
            }
            if (strcmp(method, "PATCH") == 0) {
                char *err = NULL;
                json_value *body = parse_body_object(req, &err);
                if (!body) {
                    respond_error(res, 400, "invalid_json", err ? err : "invalid JSON");
                    free(err);
                    return;
                }
                int status = 0;
                char *eerr = NULL;
                json_value *out = engine_patch_document(st, ns_name, id, body, &status, &eerr);
                free(eerr);
                json_free(body);
                respond_json(res, status, out);
                return;
            }
            if (strcmp(method, "DELETE") == 0) {
                json_value *body = json_new_object();
                json_value *ids = json_new_array();
                json_array_push(ids, json_new_string(id));
                json_obj_set(body, "ids", ids);
                int status = 0;
                char *eerr = NULL;
                json_value *out = engine_delete_documents(st, ns_name, body, &status, &eerr);
                free(eerr);
                json_free(body);
                respond_json(res, status, out);
                return;
            }
        }
        if (nseg == 5 && strcmp(seg[2], "document") == 0 && strcmp(seg[3], "file") == 0 &&
            (strcmp(method, "POST") == 0 || strcmp(method, "PATCH") == 0)) {
            handle_file_upload(s, ns_name, seg[4], req, res, strcmp(method, "PATCH") == 0);
            return;
        }
        if (nseg == 3 && strcmp(seg[2], "search") == 0 && strcmp(method, "POST") == 0) {
            char *err = NULL;
            json_value *body = parse_body_object(req, &err);
            if (!body) {
                respond_error(res, 400, "invalid_json", err ? err : "invalid JSON");
                free(err);
                return;
            }
            const char *ref = api_header(req, "x-supermemory-reference-date");
            int status = 0;
            char *eerr = NULL;
            json_value *out = engine_search(st, ns_name, body, ref, &status, &eerr);
            free(eerr);
            json_free(body);
            respond_json(res, status, out);
            return;
        }
        if (nseg == 3 && strcmp(seg[2], "profile") == 0 && strcmp(method, "POST") == 0) {
            char *err = NULL;
            json_value *body = parse_body_object(req, &err);
            if (!body) {
                respond_error(res, 400, "invalid_json", err ? err : "invalid JSON");
                free(err);
                return;
            }
            int status = 0;
            char *eerr = NULL;
            json_value *out = engine_profile(st, ns_name, body, &status, &eerr);
            free(eerr);
            json_free(body);
            respond_json(res, status, out);
            return;
        }
        if (nseg == 4 && strcmp(seg[2], "profile") == 0 && strcmp(seg[3], "buckets") == 0) {
            int status = 0;
            char *eerr = NULL;
            json_value *out = NULL;
            if (strcmp(method, "GET") == 0) {
                out = engine_buckets_get(st, ns_name, &status, &eerr);
            } else if (strcmp(method, "PUT") == 0 || strcmp(method, "DELETE") == 0) {
                char *err = NULL;
                json_value *body = parse_body_object(req, &err);
                if (!body) {
                    respond_error(res, 400, "invalid_json", err ? err : "invalid JSON");
                    free(err);
                    return;
                }
                out = strcmp(method, "PUT") == 0
                          ? engine_buckets_put(st, ns_name, body, &status, &eerr)
                          : engine_buckets_delete(st, ns_name, body, &status, &eerr);
                json_free(body);
            }
            if (out) {
                free(eerr);
                respond_json(res, status, out);
            }
            return;
        }
        if (nseg == 3 && strcmp(seg[2], "memories") == 0 && strcmp(method, "DELETE") == 0) {
            char *err = NULL;
            json_value *body = parse_body_object(req, &err);
            if (!body) {
                respond_error(res, 400, "invalid_json", err ? err : "invalid JSON");
                free(err);
                return;
            }
            int status = 0;
            char *eerr = NULL;
            json_value *out = engine_memories_delete(st, ns_name, body, &status, &eerr);
            free(eerr);
            json_free(body);
            respond_json(res, status, out);
            return;
        }
        if (nseg == 4 && strcmp(seg[2], "memories") == 0 && strcmp(seg[3], "semantic") == 0 &&
            strcmp(method, "DELETE") == 0) {
            char *err = NULL;
            json_value *body = parse_body_object(req, &err);
            if (!body) {
                respond_error(res, 400, "invalid_json", err ? err : "invalid JSON");
                free(err);
                return;
            }
            int status = 0;
            char *eerr = NULL;
            json_value *out = engine_memories_semantic_delete(st, ns_name, body, &status, &eerr);
            free(eerr);
            json_free(body);
            respond_json(res, status, out);
            return;
        }
        if (nseg == 4 && strcmp(seg[2], "memories") == 0 && strcmp(method, "GET") == 0) {
            int status = 0;
            char *eerr = NULL;
            json_value *out = engine_memory_get(st, ns_name, seg[3],
                                                query_get(params, nparams, "include"),
                                                query_get(params, nparams, "relatedLimit"),
                                                &status, &eerr);
            free(eerr);
            respond_json(res, status, out);
            return;
        }
        if (nseg == 4 && strcmp(seg[2], "list") == 0 && strcmp(method, "POST") == 0) {
            char *err = NULL;
            json_value *body = parse_body_object(req, &err);
            if (!body) {
                respond_error(res, 400, "invalid_json", err ? err : "invalid JSON");
                free(err);
                return;
            }
            int status = 0;
            char *eerr = NULL;
            json_value *out = engine_list(st, ns_name, seg[3],
                                          query_get(params, nparams, "cursor"),
                                          query_get(params, nparams, "page"),
                                          query_get(params, nparams, "limit"),
                                          query_get(params, nparams, "sort"),
                                          query_get(params, nparams, "order"),
                                          body, &status, &eerr);
            free(eerr);
            json_free(body);
            respond_json(res, status, out);
            return;
        }
        if (nseg == 5 && strcmp(seg[2], "list") == 0 && strcmp(seg[3], "documents") == 0 &&
            strcmp(seg[4], "memory-counts") == 0 && strcmp(method, "POST") == 0) {
            char *err = NULL;
            json_value *body = parse_body_object(req, &err);
            if (!body) {
                respond_error(res, 400, "invalid_json", err ? err : "invalid JSON");
                free(err);
                return;
            }
            int status = 0;
            char *eerr = NULL;
            json_value *out = engine_memory_counts(st, ns_name, body, &status, &eerr);
            free(eerr);
            json_free(body);
            respond_json(res, status, out);
            return;
        }
        if (nseg == 3 && strcmp(seg[2], "graph") == 0 && strcmp(method, "POST") == 0) {
            char *err = NULL;
            json_value *body = parse_body_object(req, &err);
            if (!body) {
                respond_error(res, 400, "invalid_json", err ? err : "invalid JSON");
                free(err);
                return;
            }
            int status = 0;
            char *eerr = NULL;
            json_value *out = engine_graph(st, ns_name,
                                           query_get(params, nparams, "cursor"),
                                           query_get(params, nparams, "limit"),
                                           query_get(params, nparams, "sort"),
                                           query_get(params, nparams, "order"),
                                           body, &status, &eerr);
            free(eerr);
            json_free(body);
            respond_json(res, status, out);
            return;
        }
        if (nseg == 3 && strcmp(seg[2], "connectors") == 0) {
            namespace_t *ns = store_find_ns(st, ns_name);
            if (!ns) {
                respond_error(res, 404, "not_found", "namespace not found");
                return;
            }
            if (strcmp(method, "GET") == 0) {
                int limit = 20, page = 1;
                if (engine_parse_int(query_get(params, nparams, "limit"), 20, 1, 100, &limit) != 0 ||
                    engine_parse_int(query_get(params, nparams, "page"), 1, 1, 1000000, &page) != 0) {
                    respond_error(res, 400, "invalid_request", "invalid pagination");
                    return;
                }
                const char *provider = query_get(params, nparams, "provider");
                size_t total = 0;
                for (size_t j = 0; j < ns->connector_len; j++) {
                    if (!provider || strcmp(ns->connectors[j].provider, provider) == 0) total++;
                }
                size_t offset = (size_t)(page - 1) * (size_t)limit;
                json_value *arr = json_new_array();
                size_t seen = 0;
                for (size_t j = 0; j < ns->connector_len; j++) {
                    if (provider && strcmp(ns->connectors[j].provider, provider) != 0) continue;
                    if (seen >= offset && seen < offset + (size_t)limit) {
                        json_array_push(arr, connector_json(&ns->connectors[j]));
                    }
                    seen++;
                }
                json_value *out = json_new_object();
                json_obj_set(out, "connectors", arr);
                json_obj_set(out, "pagination", build_pagination(total, offset, (size_t)limit));
                respond_json(res, 200, out);
                return;
            }
            if (strcmp(method, "POST") == 0) {
                char *err = NULL;
                json_value *body = parse_body_object(req, &err);
                if (!body) {
                    respond_error(res, 400, "invalid_json", err ? err : "invalid JSON");
                    free(err);
                    return;
                }
                char *verr = NULL;
                if (validate_connector_create(body, &verr) != 0) {
                    json_free(body);
                    respond_error(res, 422, "invalid_request", verr ? verr : "invalid request");
                    free(verr);
                    return;
                }
                free(verr);
                connector_t *c = ns_append_connector(ns);
                char now[32];
                store_now(st, now);
                c->id = new_connector_id(st, ns_name, json_obj_get_str(body, "provider", ""), ns->connector_len);
                c->provider = wu_strdup(json_obj_get_str(body, "provider", ""));
                c->namespace_name = wu_strdup(ns_name);
                c->authorization = wu_strdup("pending");
                c->account = json_new_object();
                c->capabilities = json_new_object();
                json_value *cfg = json_obj_get(body, "config");
                c->config = cfg && cfg->type == JSON_OBJECT ? json_clone(cfg) : json_new_object();
                c->selection = json_new_object();
                c->document_limit = (long long)json_obj_get_num(body, "documentLimit", 0);
                c->document_count = 0;
                c->latest_run = json_new_object();
                c->created_at = wu_strdup(now);
                c->updated_at = wu_strdup(now);
                json_free(body);
                ns_touch(ns, st);
                respond_json(res, 200, connector_json(c));
                return;
            }
        }
        if (nseg == 4 && strcmp(seg[2], "connectors") == 0) {
            namespace_t *ns = store_find_ns(st, ns_name);
            if (!ns) {
                respond_error(res, 404, "not_found", "namespace not found");
                return;
            }
            connector_t *c = ns_find_connector(ns, seg[3]);
            if (!c) {
                respond_error(res, 404, "not_found", "connector not found");
                return;
            }
            if (strcmp(method, "GET") == 0) {
                respond_json(res, 200, connector_json(c));
                return;
            }
            if (strcmp(method, "PATCH") == 0) {
                char *err = NULL;
                json_value *body = parse_body_object(req, &err);
                if (!body) {
                    respond_error(res, 400, "invalid_json", err ? err : "invalid JSON");
                    free(err);
                    return;
                }
                char *verr = NULL;
                if (validate_connector_patch(body, &verr) != 0) {
                    json_free(body);
                    respond_error(res, 422, "invalid_request", verr ? verr : "invalid request");
                    free(verr);
                    return;
                }
                free(verr);
                json_value *sel = json_obj_get(body, "selection");
                if (sel && sel->type == JSON_OBJECT) {
                    json_free(c->selection);
                    c->selection = json_clone(sel);
                }
                json_value *lim = json_obj_get(body, "documentLimit");
                if (lim && lim->type == JSON_NUMBER) {
                    c->document_limit = (long long)lim->u.number;
                }
                char now[32];
                store_now(st, now);
                free(c->updated_at);
                c->updated_at = wu_strdup(now);
                json_free(body);
                respond_json(res, 200, connector_json(c));
                return;
            }
            if (strcmp(method, "DELETE") == 0) {
                char idbuf[128];
                snprintf(idbuf, sizeof(idbuf), "%s", c->id);
                size_t idx = (size_t)(c - ns->connectors);
                free(c->id);
                free(c->provider);
                free(c->namespace_name);
                free(c->authorization);
                json_free(c->account);
                json_free(c->capabilities);
                json_free(c->config);
                json_free(c->selection);
                json_free(c->latest_run);
                free(c->created_at);
                free(c->updated_at);
                if (idx + 1 < ns->connector_len) {
                    memmove(&ns->connectors[idx], &ns->connectors[idx + 1],
                            (ns->connector_len - idx - 1) * sizeof(ns->connectors[0]));
                }
                ns->connector_len--;
                json_value *out = json_new_object();
                json_obj_set(out, "id", json_new_string(idbuf));
                json_obj_set(out, "deleted", json_new_bool(1));
                respond_json(res, 200, out);
                return;
            }
        }
        if (nseg == 5 && strcmp(seg[2], "connectors") == 0 && strcmp(seg[4], "sync") == 0 &&
            strcmp(method, "POST") == 0) {
            namespace_t *ns = store_find_ns(st, ns_name);
            if (!ns) {
                respond_error(res, 404, "not_found", "namespace not found");
                return;
            }
            connector_t *c = ns_find_connector(ns, seg[3]);
            if (!c) {
                respond_error(res, 404, "not_found", "connector not found");
                return;
            }
            char now[32];
            store_now(st, now);
            json_free(c->latest_run);
            json_value *run = json_new_object();
            char runid[80];
            snprintf(runid, sizeof(runid), "run_%s", c->id);
            json_obj_set(run, "id", json_new_string(runid));
            json_obj_set(run, "status", json_new_string("scaffold_complete"));
            json_obj_set(run, "startedAt", json_new_string(now));
            json_obj_set(run, "finishedAt", json_new_string(now));
            json_obj_set(run, "documentsProcessed", json_new_number(0));
            json_obj_set(run, "message", json_new_string("connector sync is a deterministic scaffold"));
            c->latest_run = run;
            free(c->updated_at);
            c->updated_at = wu_strdup(now);
            ns_touch(ns, st);
            respond_json(res, 200, connector_json(c));
            return;
        }
    }
    respond_error(res, 404, "not_found", "route not found");
}

void api_handle(server_t *s, const api_request_t *req, api_response_t *res)
{
    char *path = NULL;
    char *query = NULL;
    char *segments[MAX_SEGMENTS];
    int nseg = 0;
    char *err = NULL;
    if (parse_target(req->target, &path, &query, segments, &nseg, &err) != 0) {
        respond_error(res, 400, "invalid_request", err ? err : "invalid request");
        free(err);
        return;
    }
    kv_t *params = NULL;
    size_t nparams = 0;
    if (parse_query(query, &params, &nparams) != 0) {
        respond_error(res, 400, "invalid_query", "invalid query string");
        free(path);
        free(query);
        free_segments(segments, nseg);
        return;
    }
    handle_route(s, segments, nseg, params, nparams, req, res);
    query_free(params, nparams);
    free_segments(segments, nseg);
    free(path);
    free(query);
}
