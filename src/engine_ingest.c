#include "engine_internal.h"
#include "date.h"
#include "strutil.h"
#include "validate.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int valid_relation(const char *r)
{
    return r && (strcmp(r, "updates") == 0 || strcmp(r, "extends") == 0 || strcmp(r, "derives") == 0);
}

int engine_is_document_ready(const document_t *doc)
{
    return doc && doc->status && doc->dreaming_status &&
           strcmp(doc->status, "done") == 0 &&
           strcmp(doc->dreaming_status, "done") == 0;
}

static void doc_append_chunk(document_t *doc, chunk_t *src)
{
    if (doc->chunk_len == doc->chunk_cap) {
        size_t cap = doc->chunk_cap ? doc->chunk_cap * 2 : 4;
        chunk_t *list = realloc(doc->chunks, cap * sizeof(*list));
        if (!list) {
            free(src->id);
            free(src->document_id);
            free(src->content);
            free(src->created_at);
            json_free(src->metadata);
            return;
        }
        doc->chunks = list;
        doc->chunk_cap = cap;
    }
    doc->chunks[doc->chunk_len++] = *src;
}

void engine_process_document(store_t *st, namespace_t *ns, document_t *doc)
{
    if (!doc || !ns) {
        return;
    }
    if (doc->status && (strcmp(doc->status, "done") == 0 || strcmp(doc->status, "failed") == 0)) {
        return;
    }
    char now[32];
    store_now(st, now);

    char prev_id[64];
    prev_id[0] = '\0';
    int prev_version = 0;
    for (size_t i = 0; i < ns->memory_len; i++) {
        memory_t *m = &ns->memories[i];
        if (strcmp(m->document_id, doc->id) == 0 && m->is_latest) {
            m->is_latest = 0;
            if (!prev_id[0]) {
                snprintf(prev_id, sizeof(prev_id), "%s", m->id);
                prev_version = m->version;
            }
        }
    }

    doc_clear_chunks(doc);
    if (doc->content && doc->content[0]) {
        size_t len = strlen(doc->content);
        size_t pos = 0;
        int idx = 0;
        while (pos < len) {
            size_t remaining = len - pos;
            size_t take = remaining < 600 ? remaining : 600;
            if (remaining > 600) {
                size_t cut = 0;
                for (size_t k = take; k > 240; k--) {
                    char c = doc->content[pos + k - 1];
                    if (c == '.' || c == '!' || c == '?' || c == '\n') {
                        cut = k;
                        break;
                    }
                }
                if (cut) {
                    take = cut;
                }
                while (take > 1 && ((unsigned char)doc->content[pos + take] & 0xc0u) == 0x80u) {
                    take--;
                }
            }
            char *text = wu_strndup(doc->content + pos, take);
            if (text) {
                wu_trim(text);
            }
            if (text && text[0]) {
                chunk_t c;
                memset(&c, 0, sizeof(c));
                char cid[40];
                engine_derive_id("chk", doc->id, text, idx + 1, cid);
                c.id = wu_strdup(cid);
                c.document_id = wu_strdup(doc->id);
                c.content = text;
                c.index = idx;
                c.created_at = wu_strdup(now);
                c.metadata = doc->metadata ? json_clone(doc->metadata) : json_new_object();
                doc_append_chunk(doc, &c);
                idx++;
            } else {
                free(text);
            }
            pos += take;
        }
    }

    char *fact = engine_make_summary(doc->content);
    if (!fact || !fact[0]) {
        free(fact);
        fact = wu_strdup(doc->title && doc->title[0] ? doc->title : "(empty)");
    }

    const char *meta_rel = engine_meta_string(doc->metadata, "relation");
    char relation[16];
    relation[0] = '\0';
    if (valid_relation(meta_rel)) {
        snprintf(relation, sizeof(relation), "%s", meta_rel);
    } else if (prev_id[0]) {
        snprintf(relation, sizeof(relation), "updates");
    }

    int version = prev_id[0] ? prev_version + 1 : 1;
    char mid[40];
    engine_derive_id("mem", doc->id, fact, version, mid);
    memory_t *m = ns_append_mem(ns);
    if (!m) {
        free(fact);
        return;
    }
    m->id = wu_strdup(mid);
    m->document_id = wu_strdup(doc->id);
    m->memory = fact;
    m->metadata = doc->metadata ? json_clone(doc->metadata) : json_new_object();
    const char *meta_type = engine_meta_string(doc->metadata, "type");
    m->is_static = engine_meta_bool(doc->metadata, "static") ||
                   (meta_type && strcmp(meta_type, "static") == 0);
    m->is_inference = engine_meta_bool(doc->metadata, "inference") ||
                      engine_meta_bool(doc->metadata, "isInference");
    m->is_latest = 1;
    m->is_forgotten = 0;
    m->version = version;
    if (prev_id[0]) {
        m->parent_id = wu_strdup(prev_id);
    }
    if (relation[0]) {
        m->relation = wu_strdup(relation);
    }
    m->similarity = 0.0;
    m->created_at = wu_strdup(now);
    m->updated_at = wu_strdup(now);

    free(doc->status);
    doc->status = wu_strdup("done");
    free(doc->dreaming_status);
    doc->dreaming_status = wu_strdup("done");
    free(doc->updated_at);
    doc->updated_at = wu_strdup(now);
}

int engine_poll_if_queued(store_t *st, namespace_t *ns, document_t *doc)
{
    if (!doc) {
        return 0;
    }
    if (doc->status && (strcmp(doc->status, "done") == 0 || strcmp(doc->status, "failed") == 0)) {
        return 0;
    }
    engine_process_document(st, ns, doc);
    return 1;
}

void engine_poll_document(store_t *st, namespace_t *ns, document_t *doc)
{
    engine_poll_if_queued(st, ns, doc);
}

static void set_string_if_present(char **dst, const json_value *body, const char *key)
{
    json_value *v = json_obj_get(body, key);
    if (v && v->type == JSON_STRING) {
        free(*dst);
        *dst = wu_strdup(v->u.string.value);
    }
}

static void set_metadata_if_present(json_value **dst, const json_value *body)
{
    json_value *v = json_obj_get(body, "metadata");
    if (v && v->type == JSON_OBJECT) {
        json_free(*dst);
        *dst = json_clone(v);
    }
}

static char *derive_title(const json_value *body, const char *content, const char *file_name)
{
    if (file_name && file_name[0]) {
        return wu_strdup(file_name);
    }
    const char *meta_title = engine_meta_string(json_obj_get(body, "metadata"), "title");
    if (meta_title && meta_title[0]) {
        return wu_strdup(meta_title);
    }
    char *summary = engine_make_summary(content);
    if (!summary) {
        return wu_strdup("document");
    }
    if (strlen(summary) > 80) {
        summary[80] = '\0';
    }
    return summary;
}

json_value *engine_ingest_document(store_t *st, const char *ns_name, const json_value *body,
                                   const char *file_name, int is_file, int *status, char **err)
{
    char *verr = NULL;
    if (validate_document_create(body, &verr) != 0) {
        *status = 422;
        json_value *r = engine_error(422, "invalid_request", verr ? verr : "invalid request");
        free(verr);
        return r;
    }
    const char *content = json_obj_get_str(body, "content", "");
    namespace_t *ns = store_find_ns(st, ns_name);
    if (!ns) {
        ns = store_get_or_create_ns(st, ns_name);
    }
    if (!ns) {
        *status = 500;
        return engine_error(500, "internal_error", "unable to create namespace");
    }

    char idbuf[64];
    const char *given = json_obj_get_str(body, "id", NULL);
    if (!given || !given[0]) {
        engine_derive_id("doc", ns_name, content, 1, idbuf);
        given = idbuf;
    }

    char now[32];
    store_now(st, now);
    document_t *doc = ns_find_doc(ns, given);
    int append = doc != NULL;
    if (!doc) {
        doc = ns_append_doc(ns);
        if (!doc) {
            *status = 500;
            return engine_error(500, "internal_error", "out of memory");
        }
        doc->id = wu_strdup(given);
        doc->content = wu_strdup(content);
        doc->type = wu_strdup(is_file ? "file" : "document");
        doc->task_type = wu_strdup("memory");
        doc->dreaming = wu_strdup("dynamic");
        doc->status = wu_strdup("queued");
        doc->dreaming_status = wu_strdup("queued");
        doc->group = wu_strdup("");
        doc->date = wu_strdup("");
        doc->supporting_context = wu_strdup("");
        doc->metadata = json_new_object();
        doc->created_at = wu_strdup(now);
        doc->updated_at = wu_strdup(now);
        doc->version = 1;
        char *title = derive_title(body, content, file_name);
        doc->title = title ? title : wu_strdup("document");
        doc->summary = engine_make_summary(content);
    } else {
        doc_add_history(doc, doc->content, doc->updated_at, doc->version);
        doc->version++;
        free(doc->content);
        doc->content = wu_strdup(content);
        free(doc->summary);
        doc->summary = engine_make_summary(content);
        free(doc->status);
        doc->status = wu_strdup("queued");
        free(doc->dreaming_status);
        doc->dreaming_status = wu_strdup("queued");
        if (file_name && file_name[0]) {
            free(doc->title);
            doc->title = wu_strdup(file_name);
            free(doc->type);
            doc->type = wu_strdup("file");
        }
    }

    set_metadata_if_present(&doc->metadata, body);
    set_string_if_present(&doc->task_type, body, "taskType");
    set_string_if_present(&doc->dreaming, body, "dreaming");
    set_string_if_present(&doc->group, body, "group");
    set_string_if_present(&doc->date, body, "date");
    set_string_if_present(&doc->supporting_context, body, "supportingContext");
    if (!append && file_name == NULL) {
        const char *meta_title = engine_meta_string(doc->metadata, "title");
        if (meta_title && meta_title[0]) {
            free(doc->title);
            doc->title = wu_strdup(meta_title);
        }
    }
    ns_touch(ns, st);

    json_value *resp = json_new_object();
    json_obj_set(resp, "id", json_new_string(doc->id));
    json_obj_set(resp, "status", json_new_string(doc->status));
    json_obj_set(resp, "dreamingStatus", json_new_string(doc->dreaming_status));
    *status = 200;
    return resp;
}

json_value *engine_ingest_batch(store_t *st, const char *ns_name, const json_value *body,
                                int *status, char **err)
{
    char *verr = NULL;
    if (validate_document_batch(body, &verr) != 0) {
        *status = 422;
        json_value *r = engine_error(422, "invalid_request", verr ? verr : "invalid request");
        free(verr);
        return r;
    }
    json_value *docs = json_obj_get(body, "documents");
    json_value *results = json_new_array();
    int failed = 0;
    for (size_t i = 0; i < docs->u.array.len; i++) {
        json_value *item = json_clone(docs->u.array.items[i]);
        if (!json_obj_has(item, "taskType") && json_obj_has(body, "taskType")) {
            json_obj_set(item, "taskType", json_clone(json_obj_get(body, "taskType")));
        }
        if (!json_obj_has(item, "dreaming") && json_obj_has(body, "dreaming")) {
            json_obj_set(item, "dreaming", json_clone(json_obj_get(body, "dreaming")));
        }
        int sub_status = 0;
        char *suberr = NULL;
        json_value *r = engine_ingest_document(st, ns_name, item, NULL, 0, &sub_status, &suberr);
        json_value *entry = json_new_object();
        if (sub_status < 300 && r) {
            json_obj_set(entry, "id", json_clone(json_obj_get(r, "id")));
            json_obj_set(entry, "status", json_clone(json_obj_get(r, "status")));
            json_obj_set(entry, "dreamingStatus", json_clone(json_obj_get(r, "dreamingStatus")));
        } else {
            failed++;
            const char *id = json_obj_get_str(item, "id", "");
            json_obj_set(entry, "id", json_new_string(id));
            json_obj_set(entry, "status", json_new_string("failed"));
            json_obj_set(entry, "error", json_new_string(suberr ? suberr : "ingest failed"));
        }
        json_array_push(results, entry);
        json_free(r);
        free(suberr);
        json_free(item);
    }
    json_value *resp = json_new_object();
    json_obj_set(resp, "results", results);
    json_obj_set(resp, "count", json_new_number((double)docs->u.array.len));
    json_obj_set(resp, "failed", json_new_number((double)failed));
    *status = 200;
    (void)err;
    return resp;
}

json_value *engine_get_document(store_t *st, const char *ns_name, const char *id,
                                const char *include, int *status, char **err)
{
    (void)include;
    (void)err;
    namespace_t *ns = store_find_ns(st, ns_name);
    if (!ns) {
        *status = 404;
        return engine_error(404, "not_found", "namespace not found");
    }
    document_t *doc = ns_find_doc(ns, id);
    if (!doc) {
        *status = 404;
        return engine_error(404, "not_found", "document not found");
    }
    engine_poll_if_queued(st, ns, doc);
    *status = 200;
    return engine_document_json(ns, doc);
}

json_value *engine_patch_document(store_t *st, const char *ns_name, const char *id,
                                  const json_value *body, int *status, char **err)
{
    char *verr = NULL;
    if (validate_document_patch(body, &verr) != 0) {
        *status = 422;
        json_value *r = engine_error(422, "invalid_request", verr ? verr : "invalid request");
        free(verr);
        return r;
    }
    namespace_t *ns = store_find_ns(st, ns_name);
    if (!ns) {
        *status = 404;
        return engine_error(404, "not_found", "namespace not found");
    }
    document_t *doc = ns_find_doc(ns, id);
    if (!doc) {
        *status = 404;
        return engine_error(404, "not_found", "document not found");
    }
    json_value *content = json_obj_get(body, "content");
    if (content && content->type == JSON_STRING) {
        doc_add_history(doc, doc->content, doc->updated_at, doc->version);
        doc->version++;
        free(doc->content);
        doc->content = wu_strdup(content->u.string.value);
        free(doc->summary);
        doc->summary = engine_make_summary(doc->content);
        free(doc->status);
        doc->status = wu_strdup("queued");
        free(doc->dreaming_status);
        doc->dreaming_status = wu_strdup("queued");
    }
    set_metadata_if_present(&doc->metadata, body);
    set_string_if_present(&doc->task_type, body, "taskType");
    set_string_if_present(&doc->dreaming, body, "dreaming");
    set_string_if_present(&doc->group, body, "group");
    set_string_if_present(&doc->date, body, "date");
    set_string_if_present(&doc->supporting_context, body, "supportingContext");
    char now[32];
    store_now(st, now);
    free(doc->updated_at);
    doc->updated_at = wu_strdup(now);
    ns_touch(ns, st);

    json_value *resp = json_new_object();
    json_obj_set(resp, "id", json_new_string(doc->id));
    json_obj_set(resp, "status", json_new_string(doc->status));
    json_obj_set(resp, "dreamingStatus", json_new_string(doc->dreaming_status));
    *status = 200;
    (void)err;
    return resp;
}

json_value *engine_file_update(store_t *st, const char *ns_name, const char *id,
                               const char *content, const char *filename,
                               int *status, char **err)
{
    (void)err;
    if (!content) {
        content = "";
    }
    namespace_t *ns = store_find_ns(st, ns_name);
    if (!ns) {
        ns = store_get_or_create_ns(st, ns_name);
    }
    if (!ns) {
        *status = 500;
        return engine_error(500, "internal_error", "unable to create namespace");
    }
    char now[32];
    store_now(st, now);
    document_t *doc = ns_find_doc(ns, id);
    if (doc) {
        doc_add_history(doc, doc->content, doc->updated_at, doc->version);
        doc->version++;
        free(doc->content);
        doc->content = wu_strdup(content);
        free(doc->summary);
        doc->summary = engine_make_summary(content);
        free(doc->type);
        doc->type = wu_strdup("file");
        if (filename && filename[0]) {
            free(doc->title);
            doc->title = wu_strdup(filename);
        }
        free(doc->status);
        doc->status = wu_strdup("queued");
        free(doc->dreaming_status);
        doc->dreaming_status = wu_strdup("queued");
        free(doc->updated_at);
        doc->updated_at = wu_strdup(now);
    } else {
        doc = ns_append_doc(ns);
        if (!doc) {
            *status = 500;
            return engine_error(500, "internal_error", "out of memory");
        }
        doc->id = wu_strdup(id);
        doc->content = wu_strdup(content);
        doc->type = wu_strdup("file");
        doc->title = wu_strdup(filename && filename[0] ? filename : id);
        doc->summary = engine_make_summary(content);
        doc->task_type = wu_strdup("memory");
        doc->dreaming = wu_strdup("dynamic");
        doc->status = wu_strdup("queued");
        doc->dreaming_status = wu_strdup("queued");
        doc->group = wu_strdup("");
        doc->date = wu_strdup("");
        doc->supporting_context = wu_strdup("");
        doc->metadata = json_new_object();
        doc->created_at = wu_strdup(now);
        doc->updated_at = wu_strdup(now);
        doc->version = 1;
    }
    ns_touch(ns, st);
    json_value *resp = json_new_object();
    json_obj_set(resp, "id", json_new_string(doc->id));
    json_obj_set(resp, "status", json_new_string(doc->status));
    json_obj_set(resp, "dreamingStatus", json_new_string(doc->dreaming_status));
    *status = 200;
    return resp;
}

json_value *engine_delete_documents(store_t *st, const char *ns_name, const json_value *body,
                                    int *status, char **err)
{
    char *verr = NULL;
    if (validate_ids_body(body, &verr) != 0) {
        *status = 422;
        json_value *r = engine_error(422, "invalid_request", verr ? verr : "invalid request");
        free(verr);
        return r;
    }
    (void)err;
    namespace_t *ns = store_find_ns(st, ns_name);
    if (!ns) {
        *status = 404;
        return engine_error(404, "not_found", "namespace not found");
    }
    json_value *ids = json_obj_get(body, "ids");
    json_value *errors = json_new_array();
    int count = 0;
    for (size_t k = 0; k < ids->u.array.len; k++) {
        const char *id = ids->u.array.items[k]->u.string.value;
        int found = -1;
        for (size_t i = 0; i < ns->document_len; i++) {
            if (strcmp(ns->documents[i].id, id) == 0) {
                found = (int)i;
                break;
            }
        }
        if (found < 0) {
            json_value *e = json_new_object();
            json_obj_set(e, "id", json_new_string(id));
            json_obj_set(e, "message", json_new_string("not found"));
            json_array_push(errors, e);
            continue;
        }
        for (size_t i = ns->memory_len; i > 0; i--) {
            if (strcmp(ns->memories[i - 1].document_id, id) == 0) {
                ns_remove_mem_at(ns, i - 1);
            }
        }
        ns_remove_doc_at(ns, (size_t)found);
        count++;
    }
    ns_touch(ns, st);
    json_value *resp = json_new_object();
    json_obj_set(resp, "count", json_new_number((double)count));
    json_obj_set(resp, "errors", errors);
    *status = 200;
    return resp;
}
