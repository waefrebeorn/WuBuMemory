#include "engine_internal.h"
#include "sha256.h"
#include "strutil.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

json_value *engine_error(int status, const char *code, const char *message)
{
    json_value *root = json_new_object();
    json_value *err = json_new_object();
    json_obj_set(err, "status", json_new_number((double)status));
    json_obj_set(err, "code", json_new_string(code ? code : "error"));
    json_obj_set(err, "message", json_new_string(message ? message : ""));
    json_obj_set(root, "error", err);
    return root;
}

json_value *engine_system_json(const char *created_at, const char *updated_at)
{
    json_value *obj = json_new_object();
    json_obj_set(obj, "createdAt", json_new_string(created_at ? created_at : ""));
    json_obj_set(obj, "updatedAt", json_new_string(updated_at ? updated_at : ""));
    return obj;
}

static json_value *metadata_clone(const json_value *m)
{
    if (m && m->type == JSON_OBJECT) {
        return json_clone(m);
    }
    return json_new_object();
}

json_value *engine_chunk_json(const chunk_t *c)
{
    json_value *obj = json_new_object();
    json_obj_set(obj, "id", json_new_string(c->id));
    json_obj_set(obj, "documentId", json_new_string(c->document_id));
    json_obj_set(obj, "content", json_new_string(c->content));
    json_obj_set(obj, "index", json_new_number((double)c->index));
    json_obj_set(obj, "metadata", metadata_clone(c->metadata));
    json_obj_set(obj, "system", engine_system_json(c->created_at, c->created_at));
    return obj;
}

json_value *engine_memory_json(const memory_t *m)
{
    json_value *obj = json_new_object();
    json_obj_set(obj, "id", json_new_string(m->id));
    json_obj_set(obj, "documentId", json_new_string(m->document_id));
    json_obj_set(obj, "memory", json_new_string(m->memory));
    json_obj_set(obj, "content", json_new_string(m->memory));
    json_obj_set(obj, "metadata", metadata_clone(m->metadata));
    json_obj_set(obj, "isStatic", json_new_bool(m->is_static));
    json_obj_set(obj, "isInference", json_new_bool(m->is_inference));
    json_obj_set(obj, "isLatest", json_new_bool(m->is_latest));
    json_obj_set(obj, "isForgotten", json_new_bool(m->is_forgotten));
    json_obj_set(obj, "version", json_new_number((double)m->version));
    json_obj_set(obj, "similarity", json_new_number(m->similarity));
    json_obj_set(obj, "system", engine_system_json(m->created_at, m->updated_at));
    if (m->parent_id) {
        json_obj_set(obj, "parentId", json_new_string(m->parent_id));
    }
    if (m->relation) {
        json_obj_set(obj, "relation", json_new_string(m->relation));
    }
    return obj;
}

json_value *engine_document_json(namespace_t *ns, document_t *doc)
{
    json_value *obj = json_new_object();
    json_obj_set(obj, "id", json_new_string(doc->id));
    json_obj_set(obj, "title", json_new_string(doc->title ? doc->title : ""));
    json_obj_set(obj, "type", json_new_string(doc->type ? doc->type : "document"));
    json_obj_set(obj, "summary", json_new_string(doc->summary ? doc->summary : ""));
    json_obj_set(obj, "content", json_new_string(doc->content ? doc->content : ""));
    json_obj_set(obj, "metadata", metadata_clone(doc->metadata));
    json_obj_set(obj, "system", engine_system_json(doc->created_at, doc->updated_at));
    json_obj_set(obj, "status", json_new_string(doc->status ? doc->status : "unknown"));
    json_obj_set(obj, "dreamingStatus", json_new_string(doc->dreaming_status ? doc->dreaming_status : "unknown"));
    json_obj_set(obj, "taskType", json_new_string(doc->task_type ? doc->task_type : "memory"));
    json_obj_set(obj, "dreaming", json_new_string(doc->dreaming ? doc->dreaming : "dynamic"));
    json_obj_set(obj, "version", json_new_number((double)doc->version));
    json_obj_set(obj, "date", json_new_string(doc->date ? doc->date : ""));
    json_obj_set(obj, "group", json_new_string(doc->group ? doc->group : ""));
    json_obj_set(obj, "supportingContext", json_new_string(doc->supporting_context ? doc->supporting_context : ""));

    json_value *chunks = json_new_array();
    for (size_t i = 0; i < doc->chunk_len; i++) {
        json_array_push(chunks, engine_chunk_json(&doc->chunks[i]));
    }
    json_obj_set(obj, "chunks", chunks);

    json_value *memories = json_new_array();
    for (size_t i = 0; i < ns->memory_len; i++) {
        if (strcmp(ns->memories[i].document_id, doc->id) == 0) {
            json_array_push(memories, engine_memory_json(&ns->memories[i]));
        }
    }
    json_obj_set(obj, "memories", memories);

    json_value *history = json_new_array();
    for (size_t i = 0; i < doc->history_len; i++) {
        json_value *h = json_new_object();
        json_obj_set(h, "version", json_new_number((double)doc->history[i].version));
        json_obj_set(h, "content", json_new_string(doc->history[i].content));
        json_obj_set(h, "createdAt", json_new_string(doc->history[i].created_at));
        json_array_push(history, h);
    }
    json_obj_set(obj, "history", history);
    return obj;
}

int engine_include_has(const json_value *include, const char *key)
{
    if (!include) {
        return 0;
    }
    if (include->type == JSON_ARRAY) {
        for (size_t i = 0; i < include->u.array.len; i++) {
            json_value *item = include->u.array.items[i];
            if (item->type == JSON_STRING) {
                if (strcmp(item->u.string.value, key) == 0) {
                    return 1;
                }
                if (strcmp(item->u.string.value, "related") == 0 &&
                    (strcmp(key, "parents") == 0 || strcmp(key, "children") == 0)) {
                    return 1;
                }
            }
        }
        return 0;
    }
    if (include->type == JSON_OBJECT) {
        json_value *v = json_obj_get(include, key);
        if (v && v->type == JSON_BOOL) {
            return v->u.boolean;
        }
        if (v && v->type == JSON_OBJECT) {
            json_value *enabled = json_obj_get(v, "enabled");
            if (enabled && enabled->type == JSON_BOOL) {
                return enabled->u.boolean;
            }
            return 1;
        }
        json_value *rel = json_obj_get(include, "related");
        if (rel && rel->type == JSON_OBJECT) {
            json_value *rv = json_obj_get(rel, key);
            if (rv && rv->type == JSON_BOOL) {
                return rv->u.boolean;
            }
        }
        return 0;
    }
    return 0;
}

static int json_values_equal(const json_value *a, const json_value *b)
{
    if (!a || !b) {
        return 0;
    }
    if (a->type != b->type) {
        return 0;
    }
    switch (a->type) {
    case JSON_NULL:
        return 1;
    case JSON_BOOL:
        return a->u.boolean == b->u.boolean;
    case JSON_NUMBER:
        return a->u.number == b->u.number;
    case JSON_STRING:
        return a->u.string.len == b->u.string.len &&
               memcmp(a->u.string.value, b->u.string.value, a->u.string.len) == 0;
    case JSON_ARRAY:
    case JSON_OBJECT: {
        buf_t ba, bb;
        buf_init(&ba);
        buf_init(&bb);
        json_write_canonical(&ba, a);
        json_write_canonical(&bb, b);
        int eq = ba.len == bb.len && (ba.len == 0 || memcmp(ba.data, bb.data, ba.len) == 0);
        buf_free(&ba);
        buf_free(&bb);
        return eq;
    }
    }
    return 0;
}

static int metadata_matches(const json_value *doc_meta, const json_value *mem_meta,
                            const json_value *want)
{
    if (!want || want->type != JSON_OBJECT) {
        return 1;
    }
    for (size_t i = 0; i < want->u.object.len; i++) {
        const char *key = want->u.object.members[i].key;
        const json_value *wv = want->u.object.members[i].value;
        const json_value *dv = doc_meta && doc_meta->type == JSON_OBJECT ? json_obj_get(doc_meta, key) : NULL;
        if (!dv && mem_meta && mem_meta->type == JSON_OBJECT) {
            dv = json_obj_get(mem_meta, key);
        }
        if (!dv || !json_values_equal(dv, wv)) {
            return 0;
        }
    }
    return 1;
}

int engine_filter_match(store_t *st, const document_t *doc, const memory_t *mem,
                        const json_value *filter)
{
    (void)st;
    if (!filter || filter->type != JSON_OBJECT) {
        return 1;
    }
    if (mem) {
        json_value *is_static = json_obj_get(filter, "static");
        if (is_static && is_static->type == JSON_BOOL && (mem->is_static != 0) != (is_static->u.boolean != 0)) {
            return 0;
        }
        json_value *is_inf = json_obj_get(filter, "inference");
        if (is_inf && is_inf->type == JSON_BOOL && (mem->is_inference != 0) != (is_inf->u.boolean != 0)) {
            return 0;
        }
        json_value *latest = json_obj_get(filter, "latest");
        if (latest && latest->type == JSON_BOOL && (mem->is_latest != 0) != (latest->u.boolean != 0)) {
            return 0;
        }
        json_value *rel = json_obj_get(filter, "relation");
        if (rel && rel->type == JSON_STRING) {
            if (!mem->relation || strcmp(mem->relation, rel->u.string.value) != 0) {
                return 0;
            }
        }
    }
    if (doc) {
        json_value *meta = json_obj_get(filter, "metadata");
        if (meta && !metadata_matches(doc->metadata, mem ? mem->metadata : NULL, meta)) {
            return 0;
        }
        json_value *groupId = json_obj_get(filter, "group");
        if (groupId && groupId->type == JSON_STRING) {
            if (!doc->group || strcmp(doc->group, groupId->u.string.value) != 0) {
                return 0;
            }
        }
        json_value *taskType = json_obj_get(filter, "taskType");
        if (taskType && taskType->type == JSON_STRING) {
            if (!doc->task_type || strcmp(doc->task_type, taskType->u.string.value) != 0) {
                return 0;
            }
        }
        json_value *docId = json_obj_get(filter, "documentId");
        if (docId && docId->type == JSON_STRING) {
            if (strcmp(doc->id, docId->u.string.value) != 0) {
                return 0;
            }
        }
        json_value *docIds = json_obj_get(filter, "documentIds");
        if (docIds && docIds->type == JSON_ARRAY) {
            int found = 0;
            for (size_t i = 0; i < docIds->u.array.len; i++) {
                if (docIds->u.array.items[i]->type == JSON_STRING &&
                    strcmp(doc->id, docIds->u.array.items[i]->u.string.value) == 0) {
                    found = 1;
                    break;
                }
            }
            if (!found) {
                return 0;
            }
        }
        json_value *prefix = json_obj_get(filter, "datePrefix");
        if (prefix && prefix->type == JSON_STRING) {
            if (!doc->date || strncmp(doc->date, prefix->u.string.value, 10) != 0) {
                return 0;
            }
        }
        json_value *range = json_obj_get(filter, "dateRange");
        if (range && range->type == JSON_OBJECT) {
            const char *start = json_obj_get_str(range, "start", NULL);
            const char *end = json_obj_get_str(range, "end", NULL);
            if (!doc->date || !*doc->date) {
                return 0;
            }
            if (start && strcmp(doc->date, start) < 0) {
                return 0;
            }
            if (end && strcmp(doc->date, end) > 0) {
                return 0;
            }
        }
    }
    return 1;
}

static const char *memory_system_created(const json_value *m)
{
    json_value *sys = json_obj_get(m, "system");
    if (sys && sys->type == JSON_OBJECT) {
        return json_obj_get_str(sys, "createdAt", "");
    }
    return "";
}

static int memory_cmp_created_desc(const void *a, const void *b)
{
    const json_value *const *ma = a;
    const json_value *const *mb = b;
    int cmp = strcmp(memory_system_created(*mb), memory_system_created(*ma));
    if (cmp != 0) {
        return cmp;
    }
    return strcmp(json_obj_get_str(*ma, "id", ""), json_obj_get_str(*mb, "id", ""));
}

json_value *engine_memory_array_filtered(namespace_t *ns, const json_value *filter, int latest_only)
{
    size_t count = 0;
    for (size_t i = 0; i < ns->memory_len; i++) {
        memory_t *m = &ns->memories[i];
        if (m->is_forgotten || (latest_only && !m->is_latest)) {
            continue;
        }
        document_t *doc = ns_find_doc(ns, m->document_id);
        if (doc && strcmp(doc->status, "done") != 0) {
            continue;
        }
        if (engine_filter_match(NULL, doc, m, filter)) {
            count++;
        }
    }
    json_value **items = calloc(count ? count : 1, sizeof(*items));
    size_t n = 0;
    if (items) {
        for (size_t i = 0; i < ns->memory_len; i++) {
            memory_t *m = &ns->memories[i];
            if (m->is_forgotten || (latest_only && !m->is_latest)) {
                continue;
            }
            document_t *doc = ns_find_doc(ns, m->document_id);
            if (doc && strcmp(doc->status, "done") != 0) {
                continue;
            }
            if (engine_filter_match(NULL, doc, m, filter)) {
                items[n++] = engine_memory_json(m);
            }
        }
        qsort(items, n, sizeof(*items), memory_cmp_created_desc);
    }
    json_value *arr = json_new_array();
    for (size_t i = 0; i < n; i++) {
        json_array_push(arr, items[i]);
    }
    free(items);
    return arr;
}

void engine_derive_id(const char *prefix, const char *a, const char *b, int version, char out[40])
{
    buf_t buf;
    buf_init(&buf);
    buf_append_str(&buf, a ? a : "");
    buf_append_char(&buf, ':');
    buf_append_str(&buf, b ? b : "");
    buf_appendf(&buf, ":%d", version);
    char hex[65];
    sha256_hex(buf.data ? buf.data : "", buf.len, hex);
    snprintf(out, 40, "%s_%.16s", prefix, hex);
    buf_free(&buf);
}

int engine_parse_int(const char *s, int def, int min, int max, int *out)
{
    if (!s || !*s) {
        *out = def;
        return 0;
    }
    long long v = 0;
    if (wu_parse_ll(s, &v) != 0 || v < min || v > max) {
        return -1;
    }
    *out = (int)v;
    return 0;
}

int engine_parse_offset(const char *s, size_t *out)
{
    if (!s || !*s) {
        *out = 0;
        return 0;
    }
    long long v = 0;
    if (wu_parse_ll(s, &v) != 0 || v < 0) {
        return -1;
    }
    *out = (size_t)v;
    return 0;
}

char *engine_make_summary(const char *content)
{
    if (!content) {
        return wu_strdup("");
    }
    size_t n = strlen(content);
    size_t end = n;
    for (size_t i = 0; i < n && i < 240; i++) {
        if (content[i] == '.' || content[i] == '!' || content[i] == '?' || content[i] == '\n') {
            end = i + 1;
            break;
        }
    }
    if (end > 240) {
        end = 240;
    }
    char *out = wu_strndup(content, end);
    if (out) {
        wu_trim(out);
    }
    return out;
}

int engine_meta_bool(const json_value *metadata, const char *key)
{
    if (!metadata || metadata->type != JSON_OBJECT) {
        return 0;
    }
    json_value *v = json_obj_get(metadata, key);
    return v && v->type == JSON_BOOL && v->u.boolean;
}

const char *engine_meta_string(const json_value *metadata, const char *key)
{
    if (!metadata || metadata->type != JSON_OBJECT) {
        return NULL;
    }
    json_value *v = json_obj_get(metadata, key);
    return (v && v->type == JSON_STRING) ? v->u.string.value : NULL;
}
