#include "store.h"
#include "date.h"
#include "strutil.h"
#include <stdlib.h>
#include <string.h>

static void history_free(doc_history_t *h)
{
    free(h->content);
    free(h->created_at);
}

static void chunk_clear(chunk_t *c)
{
    free(c->id);
    free(c->document_id);
    free(c->content);
    free(c->created_at);
    json_free(c->metadata);
    memset(c, 0, sizeof(*c));
}

static void doc_free(document_t *d)
{
    free(d->id);
    free(d->title);
    free(d->type);
    free(d->content);
    free(d->summary);
    free(d->task_type);
    free(d->dreaming);
    free(d->status);
    free(d->dreaming_status);
    free(d->group);
    free(d->date);
    free(d->supporting_context);
    json_free(d->metadata);
    free(d->created_at);
    free(d->updated_at);
    for (size_t i = 0; i < d->history_len; i++) {
        history_free(&d->history[i]);
    }
    free(d->history);
    for (size_t i = 0; i < d->chunk_len; i++) {
        chunk_clear(&d->chunks[i]);
    }
    free(d->chunks);
    memset(d, 0, sizeof(*d));
}

static void mem_free(memory_t *m)
{
    free(m->id);
    free(m->document_id);
    free(m->memory);
    json_free(m->metadata);
    free(m->relation);
    free(m->parent_id);
    free(m->created_at);
    free(m->updated_at);
    memset(m, 0, sizeof(*m));
}

static void bucket_free(bucket_t *b)
{
    free(b->name);
    free(b->description);
    json_free(b->filter);
    free(b->created_at);
    memset(b, 0, sizeof(*b));
}

static void connector_free(connector_t *c)
{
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
    memset(c, 0, sizeof(*c));
}

static void ns_free(namespace_t *ns)
{
    free(ns->name);
    free(ns->supporting_context);
    free(ns->created_at);
    free(ns->updated_at);
    for (size_t i = 0; i < ns->document_len; i++) {
        doc_free(&ns->documents[i]);
    }
    free(ns->documents);
    for (size_t i = 0; i < ns->memory_len; i++) {
        mem_free(&ns->memories[i]);
    }
    free(ns->memories);
    for (size_t i = 0; i < ns->bucket_len; i++) {
        bucket_free(&ns->buckets[i]);
    }
    free(ns->buckets);
    for (size_t i = 0; i < ns->connector_len; i++) {
        connector_free(&ns->connectors[i]);
    }
    free(ns->connectors);
    memset(ns, 0, sizeof(*ns));
}

store_t *store_new(void)
{
    store_t *st = calloc(1, sizeof(*st));
    if (!st) {
        return NULL;
    }
    st->connector_credentials = json_new_object();
    json_obj_set(st->connector_credentials, "google-drive", json_new_object());
    json_obj_set(st->connector_credentials, "notion", json_new_object());
    json_obj_set(st->connector_credentials, "onedrive", json_new_object());
    json_obj_set(st->connector_credentials, "github", json_new_object());
    st->organizational_context = wu_strdup("");
    st->created_at = wu_strdup("1970-01-01T00:00:00Z");
    date_now_iso8601(st->created_at);
    return st;
}

void store_free(store_t *st)
{
    if (!st) {
        return;
    }
    for (size_t i = 0; i < st->len; i++) {
        ns_free(&st->namespaces[i]);
    }
    free(st->namespaces);
    free(st->organizational_context);
    json_free(st->connector_credentials);
    free(st->created_at);
    free(st);
}

void store_now(store_t *st, char out[32])
{
    if (st && st->fixed_now[0]) {
        memcpy(out, st->fixed_now, 32);
        return;
    }
    date_now_iso8601(out);
}

namespace_t *store_find_ns(store_t *st, const char *name)
{
    for (size_t i = 0; i < st->len; i++) {
        if (strcmp(st->namespaces[i].name, name) == 0) {
            return &st->namespaces[i];
        }
    }
    return NULL;
}

namespace_t *store_get_or_create_ns(store_t *st, const char *name)
{
    namespace_t *ns = store_find_ns(st, name);
    if (ns) {
        return ns;
    }
    if (st->len == st->cap) {
        size_t cap = st->cap ? st->cap * 2 : 8;
        namespace_t *list = realloc(st->namespaces, cap * sizeof(*list));
        if (!list) {
            return NULL;
        }
        st->namespaces = list;
        st->cap = cap;
    }
    ns = &st->namespaces[st->len++];
    memset(ns, 0, sizeof(*ns));
    ns->name = wu_strdup(name);
    ns->supporting_context = wu_strdup("");
    date_now_iso8601(ns->created_at);
    ns->updated_at = wu_strdup(ns->created_at);
    return ns;
}

int store_remove_ns(store_t *st, const char *name)
{
    for (size_t i = 0; i < st->len; i++) {
        if (strcmp(st->namespaces[i].name, name) == 0) {
            ns_free(&st->namespaces[i]);
            if (i + 1 < st->len) {
                memmove(&st->namespaces[i], &st->namespaces[i + 1],
                        (st->len - i - 1) * sizeof(st->namespaces[0]));
            }
            st->len--;
            return 1;
        }
    }
    return 0;
}

void ns_touch(namespace_t *ns, store_t *st)
{
    char now[32];
    store_now(st, now);
    free(ns->updated_at);
    ns->updated_at = wu_strdup(now);
}

document_t *ns_find_doc(namespace_t *ns, const char *id)
{
    for (size_t i = 0; i < ns->document_len; i++) {
        if (strcmp(ns->documents[i].id, id) == 0) {
            return &ns->documents[i];
        }
    }
    return NULL;
}

document_t *ns_append_doc(namespace_t *ns)
{
    if (ns->document_len == ns->document_cap) {
        size_t cap = ns->document_cap ? ns->document_cap * 2 : 8;
        document_t *list = realloc(ns->documents, cap * sizeof(*list));
        if (!list) {
            return NULL;
        }
        ns->documents = list;
        ns->document_cap = cap;
    }
    document_t *d = &ns->documents[ns->document_len++];
    memset(d, 0, sizeof(*d));
    return d;
}

void ns_remove_doc_at(namespace_t *ns, size_t idx)
{
    if (idx >= ns->document_len) {
        return;
    }
    doc_free(&ns->documents[idx]);
    if (idx + 1 < ns->document_len) {
        memmove(&ns->documents[idx], &ns->documents[idx + 1],
                (ns->document_len - idx - 1) * sizeof(ns->documents[0]));
    }
    ns->document_len--;
}

void doc_add_history(document_t *doc, const char *content, const char *created_at, int version)
{
    if (doc->history_len == doc->history_cap) {
        size_t cap = doc->history_cap ? doc->history_cap * 2 : 4;
        doc_history_t *list = realloc(doc->history, cap * sizeof(*list));
        if (!list) {
            return;
        }
        doc->history = list;
        doc->history_cap = cap;
    }
    doc_history_t *h = &doc->history[doc->history_len++];
    h->version = version;
    h->content = wu_strdup(content ? content : "");
    h->created_at = wu_strdup(created_at ? created_at : "");
}

void doc_clear_chunks(document_t *doc)
{
    for (size_t i = 0; i < doc->chunk_len; i++) {
        chunk_clear(&doc->chunks[i]);
    }
    free(doc->chunks);
    doc->chunks = NULL;
    doc->chunk_len = 0;
    doc->chunk_cap = 0;
}

memory_t *ns_find_mem(namespace_t *ns, const char *id)
{
    for (size_t i = 0; i < ns->memory_len; i++) {
        if (strcmp(ns->memories[i].id, id) == 0) {
            return &ns->memories[i];
        }
    }
    return NULL;
}

memory_t *ns_append_mem(namespace_t *ns)
{
    if (ns->memory_len == ns->memory_cap) {
        size_t cap = ns->memory_cap ? ns->memory_cap * 2 : 8;
        memory_t *list = realloc(ns->memories, cap * sizeof(*list));
        if (!list) {
            return NULL;
        }
        ns->memories = list;
        ns->memory_cap = cap;
    }
    memory_t *m = &ns->memories[ns->memory_len++];
    memset(m, 0, sizeof(*m));
    return m;
}

void ns_remove_mem_at(namespace_t *ns, size_t idx)
{
    if (idx >= ns->memory_len) {
        return;
    }
    mem_free(&ns->memories[idx]);
    if (idx + 1 < ns->memory_len) {
        memmove(&ns->memories[idx], &ns->memories[idx + 1],
                (ns->memory_len - idx - 1) * sizeof(ns->memories[0]));
    }
    ns->memory_len--;
}

bucket_t *ns_find_bucket(namespace_t *ns, const char *name)
{
    for (size_t i = 0; i < ns->bucket_len; i++) {
        if (strcmp(ns->buckets[i].name, name) == 0) {
            return &ns->buckets[i];
        }
    }
    return NULL;
}

bucket_t *ns_add_bucket(namespace_t *ns)
{
    if (ns->bucket_len == ns->bucket_cap) {
        size_t cap = ns->bucket_cap ? ns->bucket_cap * 2 : 4;
        bucket_t *list = realloc(ns->buckets, cap * sizeof(*list));
        if (!list) {
            return NULL;
        }
        ns->buckets = list;
        ns->bucket_cap = cap;
    }
    bucket_t *b = &ns->buckets[ns->bucket_len++];
    memset(b, 0, sizeof(*b));
    return b;
}

connector_t *ns_find_connector(namespace_t *ns, const char *id)
{
    for (size_t i = 0; i < ns->connector_len; i++) {
        if (strcmp(ns->connectors[i].id, id) == 0) {
            return &ns->connectors[i];
        }
    }
    return NULL;
}

connector_t *ns_append_connector(namespace_t *ns)
{
    if (ns->connector_len == ns->connector_cap) {
        size_t cap = ns->connector_cap ? ns->connector_cap * 2 : 4;
        connector_t *list = realloc(ns->connectors, cap * sizeof(*list));
        if (!list) {
            return NULL;
        }
        ns->connectors = list;
        ns->connector_cap = cap;
    }
    connector_t *c = &ns->connectors[ns->connector_len++];
    memset(c, 0, sizeof(*c));
    return c;
}
