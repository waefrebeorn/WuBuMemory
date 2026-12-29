#include "engine_internal.h"
#include "date.h"
#include "strutil.h"
#include "validate.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    json_value *value;
    const char *id;
    const char *type;
    const char *label;
    const char *created;
    const char *sortkey;
    size_t index;
} sort_item;

static double score_text(const char *query, const char *text, const char *doc_date,
                         const char *resolved_date)
{
    if (!text) {
        text = "";
    }
    double s = (double)wu_token_set_overlap(query ? query : "", text) / 1000.0;
    if (query && *query && wu_contains_nocase(text, query)) {
        s += 0.15;
    }
    if (resolved_date && *resolved_date && doc_date && strncmp(doc_date, resolved_date, 10) == 0) {
        s += 0.35;
    }
    if (s > 1.0) {
        s = 1.0;
    }
    return s;
}

static json_value *memory_relations(namespace_t *ns, const memory_t *m,
                                    int want_parents, int want_children, int limit)
{
    json_value *rel = json_new_object();
    json_value *parents = json_new_array();
    if (want_parents && m->parent_id) {
        const char *cur = m->parent_id;
        int depth = 0;
        while (cur && depth < limit) {
            memory_t *pm = ns_find_mem(ns, cur);
            if (!pm) {
                break;
            }
            json_array_push(parents, engine_memory_json(pm));
            cur = pm->parent_id;
            depth++;
        }
    }
    json_value *children = json_new_array();
    if (want_children) {
        int count = 0;
        for (size_t i = 0; i < ns->memory_len && count < limit; i++) {
            memory_t *cm = &ns->memories[i];
            if (cm->parent_id && strcmp(cm->parent_id, m->id) == 0) {
                json_array_push(children, engine_memory_json(cm));
                count++;
            }
        }
    }
    json_obj_set(rel, "parents", parents);
    json_obj_set(rel, "children", children);
    return rel;
}

static const memory_t *latest_memory_for_doc(namespace_t *ns, const char *doc_id)
{
    const memory_t *found = NULL;
    for (size_t i = 0; i < ns->memory_len; i++) {
        if (strcmp(ns->memories[i].document_id, doc_id) == 0 && ns->memories[i].is_latest) {
            found = &ns->memories[i];
            break;
        }
    }
    return found;
}

static json_value *make_search_event(json_value *result, const char *id, const char *type,
                                     const char *doc_id, const char *doc_title, const char *content,
                                     const json_value *metadata, int version, int is_latest,
                                     int is_inference, int is_static, const char *relation,
                                     double similarity, const char *created_at, const char *updated_at,
                                     const char *kind_field)
{
    json_obj_set(result, "id", json_new_string(id));
    json_obj_set(result, "type", json_new_string(type));
    json_obj_set(result, "documentId", json_new_string(doc_id));
    json_obj_set(result, "documentTitle", json_new_string(doc_title ? doc_title : ""));
    json_obj_set(result, "content", json_new_string(content ? content : ""));
    json_obj_set(result, kind_field, json_new_string(content ? content : ""));
    json_obj_set(result, "metadata", metadata && metadata->type == JSON_OBJECT ? json_clone(metadata) : json_new_object());
    json_obj_set(result, "similarity", json_new_number(similarity));
    json_obj_set(result, "version", json_new_number((double)version));
    json_obj_set(result, "isLatest", json_new_bool(is_latest));
    json_obj_set(result, "isInference", json_new_bool(is_inference));
    json_obj_set(result, "isStatic", json_new_bool(is_static));
    json_obj_set(result, "system", engine_system_json(created_at, updated_at));
    if (relation) {
        json_obj_set(result, "relation", json_new_string(relation));
    }
    return result;
}

static int result_cmp_asc(const void *a, const void *b)
{
    const json_value *const *ra = a;
    const json_value *const *rb = b;
    double sa = json_obj_get_num(*ra, "similarity", 0);
    double sb = json_obj_get_num(*rb, "similarity", 0);
    if (sa > sb) return -1;
    if (sa < sb) return 1;
    int t = strcmp(json_obj_get_str(*ra, "type", ""), json_obj_get_str(*rb, "type", ""));
    if (t != 0) return t;
    return strcmp(json_obj_get_str(*ra, "id", ""), json_obj_get_str(*rb, "id", ""));
}

json_value *engine_search(store_t *st, const char *ns_name, const json_value *body,
                          const char *reference_date, int *status, char **err)
{
    char *verr = NULL;
    if (validate_search_request(body, &verr) != 0) {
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
    char ref_day[11];
    ref_day[0] = '\0';
    if (reference_date && *reference_date) {
        if (!date_is_iso8601(reference_date)) {
            *status = 400;
            return engine_error(400, "invalid_reference_date", "x-supermemory-reference-date must be ISO8601");
        }
        memcpy(ref_day, reference_date, 10);
        ref_day[10] = '\0';
    }

    const char *query = json_obj_get_str(body, "query", "");
    const char *mode = json_obj_get_str(body, "searchMode", "hybrid");
    int limit = 10;
    if (engine_parse_int(json_obj_get_str(body, "limit", NULL), 10, 1, 100, &limit) != 0) {
        *status = 422;
        return engine_error(422, "invalid_request", "limit out of range");
    }
    double threshold = json_obj_get_num(body, "threshold", 0.0);
    json_value *filter = json_obj_get(body, "filter");
    json_value *include = json_obj_get(body, "include");
    int want_parents = engine_include_has(include, "parents") || engine_include_has(include, "related");
    int want_children = engine_include_has(include, "children") || engine_include_has(include, "related");

    char resolved[11];
    char matched[64];
    resolved[0] = '\0';
    matched[0] = '\0';
    if (ref_day[0]) {
        date_resolve_relative(query, ref_day, resolved, sizeof(resolved), matched, sizeof(matched));
    }

    json_value **all = NULL;
    size_t count = 0;
    size_t cap = 0;

    for (size_t di = 0; di < ns->document_len; di++) {
        document_t *doc = &ns->documents[di];
        if (!doc->status || strcmp(doc->status, "done") != 0) {
            continue;
        }
        if (!engine_filter_match(st, doc, NULL, filter)) {
            continue;
        }
        if (strcmp(mode, "chunks") == 0 || strcmp(mode, "hybrid") == 0) {
            for (size_t ci = 0; ci < doc->chunk_len; ci++) {
                chunk_t *c = &doc->chunks[ci];
                double s = score_text(query, c->content, doc->date, resolved);
                if (s <= 0.0 || s < threshold) {
                    continue;
                }
                json_value *r = json_new_object();
                const memory_t *lm = latest_memory_for_doc(ns, doc->id);
                make_search_event(r, c->id, "chunk", doc->id, doc->title, c->content,
                                  c->metadata, lm ? lm->version : (int)doc->version,
                                  lm ? lm->is_latest : 1, lm ? lm->is_inference : 0,
                                  lm ? lm->is_static : 0, lm ? lm->relation : NULL,
                                  s, c->created_at, c->created_at, "chunk");
                if (lm && (want_parents || want_children)) {
                    json_value *rel = memory_relations(ns, lm, want_parents, want_children, 10);
                    json_obj_set(r, "related", rel);
                }
                if (count == cap) {
                    size_t ncap = cap ? cap * 2 : 16;
                    json_value **list = realloc(all, ncap * sizeof(*list));
                    if (!list) {
                        json_free(r);
                        continue;
                    }
                    all = list;
                    cap = ncap;
                }
                all[count++] = r;
            }
        }
        if (strcmp(mode, "memories") == 0 || strcmp(mode, "hybrid") == 0) {
            for (size_t mi = 0; mi < ns->memory_len; mi++) {
                memory_t *m = &ns->memories[mi];
                if (strcmp(m->document_id, doc->id) != 0 || !m->is_latest || m->is_forgotten) {
                    continue;
                }
                double s = score_text(query, m->memory, doc->date, resolved);
                if (s <= 0.0 || s < threshold) {
                    continue;
                }
                json_value *r = json_new_object();
                make_search_event(r, m->id, "memory", doc->id, doc->title, m->memory,
                                  m->metadata, m->version, m->is_latest, m->is_inference,
                                  m->is_static, m->relation, s, m->created_at, m->updated_at, "memory");
                if (want_parents || want_children) {
                    json_value *rel = memory_relations(ns, m, want_parents, want_children, 10);
                    json_obj_set(r, "related", rel);
                }
                if (count == cap) {
                    size_t ncap = cap ? cap * 2 : 16;
                    json_value **list = realloc(all, ncap * sizeof(*list));
                    if (!list) {
                        json_free(r);
                        continue;
                    }
                    all = list;
                    cap = ncap;
                }
                all[count++] = r;
            }
        }
    }

    if (count > 1) {
        qsort(all, count, sizeof(*all), result_cmp_asc);
    }
    size_t emit = count;
    if ((int)emit > limit) {
        emit = (size_t)limit;
    }
    json_value *results = json_new_array();
    for (size_t i = 0; i < emit; i++) {
        json_array_push(results, all[i]);
    }
    for (size_t i = emit; i < count; i++) {
        json_free(all[i]);
    }
    free(all);

    json_value *resp = json_new_object();
    json_obj_set(resp, "results", results);
    json_obj_set(resp, "searchTime", json_new_number(0.0001 * (double)emit));
    json_obj_set(resp, "searchMode", json_new_string(mode));
    if (ref_day[0]) {
        json_obj_set(resp, "referenceDate", json_new_string(ref_day));
        if (resolved[0]) {
            json_obj_set(resp, "resolvedDate", json_new_string(resolved));
            json_obj_set(resp, "matchedPhrase", json_new_string(matched));
        } else {
            json_obj_set(resp, "resolvedDate", json_new_null());
            json_obj_set(resp, "matchedPhrase", json_new_null());
        }
    } else {
        json_obj_set(resp, "referenceDate", json_new_null());
    }
    *status = 200;
    return resp;
}

static json_value *clone_filter_with_static(const json_value *filter, int value, int set_it)
{
    json_value *out = (filter && filter->type == JSON_OBJECT) ? json_clone(filter) : json_new_object();
    if (set_it) {
        json_obj_set(out, "static", json_new_bool(value));
    }
    return out;
}

static json_value *merge_filters(const json_value *base, const json_value *extra)
{
    json_value *out = (base && base->type == JSON_OBJECT) ? json_clone(base) : json_new_object();
    if (extra && extra->type == JSON_OBJECT) {
        for (size_t i = 0; i < extra->u.object.len; i++) {
            json_obj_set(out, extra->u.object.members[i].key,
                         json_clone(extra->u.object.members[i].value));
        }
    }
    return out;
}

static json_value *bucket_array_json(namespace_t *ns)
{
    json_value *arr = json_new_array();
    for (size_t i = 0; i < ns->bucket_len; i++) {
        bucket_t *b = &ns->buckets[i];
        json_value *o = json_new_object();
        json_obj_set(o, "name", json_new_string(b->name));
        json_obj_set(o, "description", json_new_string(b->description ? b->description : ""));
        json_obj_set(o, "filter", b->filter ? json_clone(b->filter) : json_new_object());
        json_array_push(arr, o);
    }
    return arr;
}

json_value *engine_profile(store_t *st, const char *ns_name, const json_value *body,
                           int *status, char **err)
{
    char *verr = NULL;
    if (validate_profile_request(body, &verr) != 0) {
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
    json_value *filter = json_obj_get(body, "filter");
    json_value *f_static = clone_filter_with_static(filter, 1, 1);
    json_value *f_dynamic = clone_filter_with_static(filter, 0, 1);
    json_value *static_arr = engine_memory_array_filtered(ns, f_static, 1);
    json_value *dynamic_arr = engine_memory_array_filtered(ns, f_dynamic, 1);
    json_free(f_static);
    json_free(f_dynamic);

    json_value *bucket_defs = json_obj_get(body, "buckets");
    json_value *buckets_out = json_new_array();
    if (bucket_defs && bucket_defs->type == JSON_ARRAY) {
        for (size_t i = 0; i < bucket_defs->u.array.len; i++) {
            json_value *b = bucket_defs->u.array.items[i];
            json_value *merged = merge_filters(filter, json_obj_get(b, "filter"));
            json_value *mems = engine_memory_array_filtered(ns, merged, 1);
            json_value *o = json_new_object();
            json_obj_set(o, "name", json_new_string(json_obj_get_str(b, "name", "")));
            json_obj_set(o, "description", json_new_string(json_obj_get_str(b, "description", "")));
            json_obj_set(o, "memories", mems);
            json_array_push(buckets_out, o);
            json_free(merged);
        }
    } else {
        for (size_t i = 0; i < ns->bucket_len; i++) {
            bucket_t *b = &ns->buckets[i];
            json_value *merged = merge_filters(filter, b->filter);
            json_value *mems = engine_memory_array_filtered(ns, merged, 1);
            json_value *o = json_new_object();
            json_obj_set(o, "name", json_new_string(b->name));
            json_obj_set(o, "description", json_new_string(b->description ? b->description : ""));
            json_obj_set(o, "memories", mems);
            json_array_push(buckets_out, o);
            json_free(merged);
        }
    }
    json_value *profile = json_new_object();
    json_obj_set(profile, "static", static_arr);
    json_obj_set(profile, "dynamic", dynamic_arr);
    json_obj_set(profile, "buckets", buckets_out);
    json_obj_set(profile, "totalMemories",
                 json_new_number((double)(json_array_len(static_arr) + json_array_len(dynamic_arr))));
    json_value *resp = json_new_object();
    json_obj_set(resp, "profile", profile);
    *status = 200;
    return resp;
}

static void clear_buckets(namespace_t *ns)
{
    for (size_t i = 0; i < ns->bucket_len; i++) {
        free(ns->buckets[i].name);
        free(ns->buckets[i].description);
        json_free(ns->buckets[i].filter);
        free(ns->buckets[i].created_at);
    }
    free(ns->buckets);
    ns->buckets = NULL;
    ns->bucket_len = 0;
    ns->bucket_cap = 0;
}

json_value *engine_buckets_get(store_t *st, const char *ns_name, int *status, char **err)
{
    (void)err;
    namespace_t *ns = store_find_ns(st, ns_name);
    if (!ns) {
        *status = 404;
        return engine_error(404, "not_found", "namespace not found");
    }
    json_value *resp = json_new_object();
    json_obj_set(resp, "buckets", bucket_array_json(ns));
    *status = 200;
    return resp;
}

json_value *engine_buckets_put(store_t *st, const char *ns_name, const json_value *body,
                               int *status, char **err)
{
    char *verr = NULL;
    if (validate_buckets_body(body, &verr) != 0) {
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
    json_value *arr = json_obj_get(body, "buckets");
    clear_buckets(ns);
    char now[32];
    store_now(st, now);
    for (size_t i = 0; i < arr->u.array.len; i++) {
        json_value *b = arr->u.array.items[i];
        bucket_t *dst = ns_add_bucket(ns);
        if (!dst) {
            continue;
        }
        dst->name = wu_strdup(json_obj_get_str(b, "name", ""));
        dst->description = wu_strdup(json_obj_get_str(b, "description", ""));
        json_value *f = json_obj_get(b, "filter");
        dst->filter = (f && f->type == JSON_OBJECT) ? json_clone(f) : json_new_object();
        dst->created_at = wu_strdup(now);
    }
    json_value *resp = json_new_object();
    json_obj_set(resp, "buckets", bucket_array_json(ns));
    *status = 200;
    return resp;
}

json_value *engine_buckets_delete(store_t *st, const char *ns_name, const json_value *body,
                                  int *status, char **err)
{
    char *verr = NULL;
    if (validate_buckets_body(body, &verr) != 0) {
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
    json_value *arr = json_obj_get(body, "buckets");
    for (size_t k = 0; k < arr->u.array.len; k++) {
        json_value *b = arr->u.array.items[k];
        const char *name = (b->type == JSON_STRING) ? b->u.string.value :
                           (b->type == JSON_OBJECT ? json_obj_get_str(b, "name", "") : "");
        for (size_t i = 0; i < ns->bucket_len; i++) {
            if (strcmp(ns->buckets[i].name, name) == 0) {
                free(ns->buckets[i].name);
                free(ns->buckets[i].description);
                json_free(ns->buckets[i].filter);
                free(ns->buckets[i].created_at);
                if (i + 1 < ns->bucket_len) {
                    memmove(&ns->buckets[i], &ns->buckets[i + 1],
                            (ns->bucket_len - i - 1) * sizeof(ns->buckets[0]));
                }
                ns->bucket_len--;
                break;
            }
        }
    }
    json_value *resp = json_new_object();
    json_obj_set(resp, "buckets", bucket_array_json(ns));
    *status = 200;
    return resp;
}

static int include_wants(const char *include, const char *key)
{
    if (!include || !*include) {
        return 0;
    }
    if (wu_contains_nocase(include, key)) {
        return 1;
    }
    if (strcmp(key, "parents") == 0 || strcmp(key, "children") == 0) {
        return wu_contains_nocase(include, "related");
    }
    return 0;
}

json_value *engine_memory_get(store_t *st, const char *ns_name, const char *id,
                              const char *include, const char *related_limit,
                              int *status, char **err)
{
    (void)err;
    namespace_t *ns = store_find_ns(st, ns_name);
    if (!ns) {
        *status = 404;
        return engine_error(404, "not_found", "namespace not found");
    }
    memory_t *m = ns_find_mem(ns, id);
    if (!m) {
        *status = 404;
        return engine_error(404, "not_found", "memory not found");
    }
    int limit = 10;
    if (engine_parse_int(related_limit, 10, 1, 100, &limit) != 0) {
        *status = 400;
        return engine_error(400, "invalid_request", "relatedLimit out of range");
    }
    int want_parents = include_wants(include, "parents");
    int want_children = include_wants(include, "children");
    json_value *resp = engine_memory_json(m);
    if (want_parents || want_children) {
        json_value *rel = memory_relations(ns, m, want_parents, want_children, limit);
        json_obj_set(resp, "related", rel);
        json_value *included = json_new_object();
        json_obj_set(included, "parents", want_parents ? json_clone(json_obj_get(json_obj_get(resp, "related"), "parents")) : json_new_array());
        json_obj_set(included, "children", want_children ? json_clone(json_obj_get(json_obj_get(resp, "related"), "children")) : json_new_array());
        json_obj_set(resp, "included", included);
    }
    *status = 200;
    return resp;
}

static int find_mem_index(namespace_t *ns, const char *id)
{
    for (size_t i = 0; i < ns->memory_len; i++) {
        if (strcmp(ns->memories[i].id, id) == 0) {
            return (int)i;
        }
    }
    return -1;
}

static int superseded_contains(json_value *arr, const char *id)
{
    for (size_t i = 0; i < arr->u.array.len; i++) {
        if (arr->u.array.items[i]->type == JSON_STRING &&
            strcmp(arr->u.array.items[i]->u.string.value, id) == 0) {
            return 1;
        }
    }
    return 0;
}

static int delete_memory_id(namespace_t *ns, const char *id, json_value *matches,
                            json_value *errors, json_value *superseded)
{
    int idx = find_mem_index(ns, id);
    if (idx < 0) {
        json_value *e = json_new_object();
        json_obj_set(e, "id", json_new_string(id));
        json_obj_set(e, "message", json_new_string("not found"));
        json_array_push(errors, e);
        return 0;
    }
    memory_t *m = &ns->memories[idx];
    json_value *match = json_new_object();
    json_obj_set(match, "id", json_new_string(m->id));
    json_obj_set(match, "documentId", json_new_string(m->document_id));
    json_obj_set(match, "memory", json_new_string(m->memory));
    json_array_push(matches, match);
    char *parent = m->parent_id ? wu_strdup(m->parent_id) : NULL;
    ns_remove_mem_at(ns, (size_t)idx);
    for (size_t i = 0; i < ns->memory_len; i++) {
        memory_t *cm = &ns->memories[i];
        if (cm->parent_id && strcmp(cm->parent_id, id) == 0) {
            free(cm->parent_id);
            cm->parent_id = parent ? wu_strdup(parent) : NULL;
            if (!superseded_contains(superseded, cm->id)) {
                json_array_push(superseded, json_new_string(cm->id));
            }
        }
    }
    free(parent);
    return 1;
}

json_value *engine_memories_delete(store_t *st, const char *ns_name, const json_value *body,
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
    json_value *matches = json_new_array();
    json_value *errors = json_new_array();
    json_value *superseded = json_new_array();
    int count = 0;
    for (size_t k = 0; k < ids->u.array.len; k++) {
        count += delete_memory_id(ns, ids->u.array.items[k]->u.string.value,
                                  matches, errors, superseded);
    }
    ns_touch(ns, st);
    json_value *resp = json_new_object();
    json_obj_set(resp, "count", json_new_number((double)count));
    json_obj_set(resp, "errors", errors);
    json_obj_set(resp, "matches", matches);
    json_obj_set(resp, "superseded", superseded);
    *status = 200;
    return resp;
}

json_value *engine_memories_semantic_delete(store_t *st, const char *ns_name,
                                            const json_value *body, int *status, char **err)
{
    char *verr = NULL;
    if (validate_semantic_delete(body, &verr) != 0) {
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
    const char *query = json_obj_get_str(body, "query", "");
    int dry_run = json_obj_get_bool(body, "dryRun", 0);
    json_value *matches = json_new_array();
    json_value *superseded = json_new_array();
    json_value *errors = json_new_array();
    char **ids = NULL;
    size_t id_count = 0;
    for (size_t i = 0; i < ns->memory_len; i++) {
        memory_t *m = &ns->memories[i];
        if (m->is_forgotten) {
            continue;
        }
        double s = score_text(query, m->memory, NULL, NULL);
        if (s <= 0.0) {
            continue;
        }
        json_value *match = engine_memory_json(m);
        json_obj_set(match, "similarity", json_new_number(s));
        json_array_push(matches, match);
        if (!dry_run) {
            char **list = realloc(ids, (id_count + 1) * sizeof(*list));
            if (list) {
                ids = list;
                ids[id_count++] = wu_strdup(m->id);
            }
        }
    }
    int count = (int)json_array_len(matches);
    if (!dry_run) {
        count = 0;
        for (size_t i = 0; i < id_count; i++) {
            json_value *tmp_matches = json_new_array();
            count += delete_memory_id(ns, ids[i], tmp_matches, errors, superseded);
            json_free(tmp_matches);
            free(ids[i]);
        }
        free(ids);
        ns_touch(ns, st);
    }
    json_value *resp = json_new_object();
    json_obj_set(resp, "count", json_new_number((double)count));
    json_obj_set(resp, "errors", errors);
    json_obj_set(resp, "matches", matches);
    json_obj_set(resp, "superseded", superseded);
    json_obj_set(resp, "dryRun", json_new_bool(dry_run));
    *status = 200;
    return resp;
}

static const char *item_key(const json_value *v, const char *sort)
{
    if (strcmp(sort, "id") == 0) {
        return json_obj_get_str(v, "id", "");
    }
    if (strcmp(sort, "label") == 0) {
        json_value *title = json_obj_get(v, "title");
        if (title && title->type == JSON_STRING) {
            return title->u.string.value;
        }
        return json_obj_get_str(v, "memory", json_obj_get_str(v, "content", ""));
    }
    if (strcmp(sort, "createdAt") == 0 || strcmp(sort, "updatedAt") == 0) {
        json_value *sys = json_obj_get(v, "system");
        if (sys && sys->type == JSON_OBJECT) {
            const char *t = json_obj_get_str(sys, strcmp(sort, "updatedAt") == 0 ? "updatedAt" : "createdAt", "");
            if (t && *t) {
                return t;
            }
        }
        return json_obj_get_str(v, "id", "");
    }
    return json_obj_get_str(v, "id", "");
}

static void sort_json_items(sort_item *items, size_t n, const char *sort, int desc)
{
    for (size_t i = 1; i < n; i++) {
        sort_item key = items[i];
        key.sortkey = item_key(key.value, sort);
        size_t j = i;
        while (j > 0) {
            items[j - 1].sortkey = item_key(items[j - 1].value, sort);
            const char *ka = items[j - 1].sortkey;
            const char *kb = key.sortkey;
            int c = desc ? -strcmp(ka, kb) : strcmp(ka, kb);
            if (c > 0 || (c == 0 && strcmp(items[j - 1].id, key.id) > 0)) {
                items[j] = items[j - 1];
                j--;
            } else {
                break;
            }
        }
        items[j] = key;
    }
}

json_value *engine_list(store_t *st, const char *ns_name, const char *type,
                        const char *cursor, const char *page_s, const char *limit_s,
                        const char *sort_s, const char *order_s, const json_value *body,
                        int *status, char **err)
{
    char *verr = NULL;
    if (validate_list_request(body, &verr) != 0) {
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
    if (strcmp(type, "documents") != 0 && strcmp(type, "memories") != 0 && strcmp(type, "chunks") != 0) {
        *status = 400;
        return engine_error(400, "invalid_type", "type must be documents, memories, or chunks");
    }
    int limit = 20;
    if (engine_parse_int(limit_s, 20, 1, 100, &limit) != 0) {
        *status = 400;
        return engine_error(400, "invalid_request", "limit out of range");
    }
    int page = 1;
    if (engine_parse_int(page_s, 1, 1, 1000000, &page) != 0) {
        *status = 400;
        return engine_error(400, "invalid_request", "page out of range");
    }
    size_t offset = 0;
    if (cursor && *cursor) {
        if (engine_parse_offset(cursor, &offset) != 0) {
            *status = 400;
            return engine_error(400, "invalid_request", "invalid cursor");
        }
    } else {
        offset = (size_t)(page - 1) * (size_t)limit;
    }
    const char *sort = sort_s && *sort_s ? sort_s : "createdAt";
    const char *order = order_s && *order_s ? order_s : "asc";
    if (strcmp(sort, "id") != 0 && strcmp(sort, "createdAt") != 0 &&
        strcmp(sort, "updatedAt") != 0 && strcmp(sort, "label") != 0) {
        *status = 400;
        return engine_error(400, "invalid_request", "unsupported sort");
    }
    if (strcmp(order, "asc") != 0 && strcmp(order, "desc") != 0) {
        *status = 400;
        return engine_error(400, "invalid_request", "order must be asc or desc");
    }
    int desc = strcmp(order, "desc") == 0;
    json_value *filter = json_obj_get(body, "filter");

    sort_item *items = NULL;
    size_t count = 0, cap = 0;
    if (strcmp(type, "documents") == 0) {
        for (size_t i = 0; i < ns->document_len; i++) {
            document_t *d = &ns->documents[i];
            if (!engine_filter_match(st, d, NULL, filter)) {
                continue;
            }
            if (count == cap) {
                size_t ncap = cap ? cap * 2 : 16;
                sort_item *list = realloc(items, ncap * sizeof(*list));
                if (!list) break;
                items = list;
                cap = ncap;
            }
            sort_item *it = &items[count++];
            memset(it, 0, sizeof(*it));
            it->value = engine_document_json(ns, d);
            it->id = d->id;
            it->type = "document";
            it->label = d->title;
        }
    } else if (strcmp(type, "memories") == 0) {
        for (size_t i = 0; i < ns->memory_len; i++) {
            memory_t *m = &ns->memories[i];
            if (m->is_forgotten) {
                continue;
            }
            document_t *d = ns_find_doc(ns, m->document_id);
            if (!engine_filter_match(st, d, m, filter)) {
                continue;
            }
            if (count == cap) {
                size_t ncap = cap ? cap * 2 : 16;
                sort_item *list = realloc(items, ncap * sizeof(*list));
                if (!list) break;
                items = list;
                cap = ncap;
            }
            sort_item *it = &items[count++];
            memset(it, 0, sizeof(*it));
            it->value = engine_memory_json(m);
            it->id = m->id;
            it->type = "memory";
            it->label = m->memory;
        }
    } else {
        for (size_t i = 0; i < ns->document_len; i++) {
            document_t *d = &ns->documents[i];
            if (!engine_filter_match(st, d, NULL, filter)) {
                continue;
            }
            for (size_t ci = 0; ci < d->chunk_len; ci++) {
                chunk_t *c = &d->chunks[ci];
                if (count == cap) {
                    size_t ncap = cap ? cap * 2 : 16;
                    sort_item *list = realloc(items, ncap * sizeof(*list));
                    if (!list) break;
                    items = list;
                    cap = ncap;
                }
                sort_item *it = &items[count++];
                memset(it, 0, sizeof(*it));
                it->value = engine_chunk_json(c);
                it->id = c->id;
                it->type = "chunk";
                it->label = c->content;
            }
        }
    }
    if (count > 1) {
        sort_json_items(items, count, sort, desc);
    }
    if (offset > count) {
        offset = count;
    }
    size_t page_count = count - offset;
    if (page_count > (size_t)limit) {
        page_count = (size_t)limit;
    }
    json_value *docs = json_new_array();
    json_value *chunks = json_new_array();
    json_value *memories = json_new_array();
    for (size_t i = 0; i < page_count; i++) {
        sort_item *it = &items[offset + i];
        if (strcmp(type, "documents") == 0) {
            json_array_push(docs, it->value);
        } else if (strcmp(type, "chunks") == 0) {
            json_array_push(chunks, it->value);
        } else {
            json_array_push(memories, it->value);
        }
    }
    for (size_t i = 0; i < count; i++) {
        if (i < offset || i >= offset + page_count) {
            json_free(items[i].value);
        }
    }
    free(items);

    int total_pages = (int)((count + (size_t)limit - 1) / (size_t)limit);
    int has_more = offset + page_count < count;
    json_value *pagination = json_new_object();
    json_obj_set(pagination, "page", json_new_number((double)(offset / (size_t)limit + 1)));
    json_obj_set(pagination, "limit", json_new_number((double)limit));
    json_obj_set(pagination, "total", json_new_number((double)count));
    json_obj_set(pagination, "totalPages", json_new_number((double)total_pages));
    json_obj_set(pagination, "hasMore", json_new_bool(has_more));
    if (has_more) {
        char next[32];
        snprintf(next, sizeof(next), "%zu", offset + page_count);
        json_obj_set(pagination, "nextCursor", json_new_string(next));
    } else {
        json_obj_set(pagination, "nextCursor", json_new_null());
    }
    json_value *resp = json_new_object();
    json_obj_set(resp, "documents", docs);
    json_obj_set(resp, "chunks", chunks);
    json_obj_set(resp, "memories", memories);
    json_obj_set(resp, "pagination", pagination);
    *status = 200;
    return resp;
}

typedef struct {
    char *id;
    char *type;
    char *label;
    char *created;
    char *content;
    char *doc_id;
    json_value *node;
    size_t index;
} graph_node;

typedef struct {
    char *id;
    char *source;
    char *target;
    char *type;
    char *relation;
    double similarity;
    size_t hi;
} graph_edge;

static void graph_node_free(graph_node *n)
{
    free(n->id);
    free(n->type);
    free(n->label);
    free(n->created);
    free(n->content);
    free(n->doc_id);
    json_free(n->node);
}

static int graph_node_cmp(const graph_node *a, const graph_node *b, const char *sort, int desc)
{
    const char *ka = a->id;
    const char *kb = b->id;
    if (strcmp(sort, "type") == 0) {
        ka = a->type;
        kb = b->type;
    } else if (strcmp(sort, "label") == 0) {
        ka = a->label;
        kb = b->label;
    } else if (strcmp(sort, "createdAt") == 0) {
        ka = a->created;
        kb = b->created;
    }
    int c = desc ? -strcmp(ka, kb) : strcmp(ka, kb);
    if (c == 0) {
        c = strcmp(a->id, b->id);
    }
    return c;
}

static void graph_nodes_sort(graph_node *nodes, size_t n, const char *sort, int desc)
{
    for (size_t i = 1; i < n; i++) {
        graph_node key = nodes[i];
        size_t j = i;
        while (j > 0 && graph_node_cmp(&nodes[j - 1], &key, sort, desc) > 0) {
            nodes[j] = nodes[j - 1];
            j--;
        }
        nodes[j] = key;
    }
}

static int edge_cmp_desc(const void *a, const void *b)
{
    const graph_edge *ea = a;
    const graph_edge *eb = b;
    if (ea->similarity > eb->similarity) return -1;
    if (ea->similarity < eb->similarity) return 1;
    int c = strcmp(ea->source, eb->source);
    if (c != 0) return c;
    return strcmp(ea->target, eb->target);
}

static int find_node_index(graph_node *nodes, size_t n, const char *id)
{
    for (size_t i = 0; i < n; i++) {
        if (strcmp(nodes[i].id, id) == 0) {
            return (int)i;
        }
    }
    return -1;
}

json_value *engine_graph(store_t *st, const char *ns_name, const char *cursor,
                         const char *limit_s, const char *sort_q, const char *order_q,
                         const json_value *body, int *status, char **err)
{
    char *verr = NULL;
    if (validate_graph_request(body, &verr) != 0) {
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
    int limit = 20;
    if (engine_parse_int(limit_s, 20, 1, 100, &limit) != 0) {
        *status = 400;
        return engine_error(400, "invalid_request", "limit out of range");
    }
    size_t offset = 0;
    if (cursor && *cursor) {
        if (engine_parse_offset(cursor, &offset) != 0) {
            *status = 400;
            return engine_error(400, "invalid_request", "invalid cursor");
        }
    }
    const char *sort = json_obj_get_str(body, "sort", NULL);
    if (!sort && sort_q && *sort_q) sort = sort_q;
    if (!sort) sort = "createdAt";
    const char *order = json_obj_get_str(body, "order", NULL);
    if (!order && order_q && *order_q) order = order_q;
    if (!order) order = "asc";
    if (strcmp(sort, "id") != 0 && strcmp(sort, "createdAt") != 0 &&
        strcmp(sort, "type") != 0 && strcmp(sort, "label") != 0) {
        *status = 400;
        return engine_error(400, "invalid_request", "unsupported sort");
    }
    if (strcmp(order, "asc") != 0 && strcmp(order, "desc") != 0) {
        *status = 400;
        return engine_error(400, "invalid_request", "order must be asc or desc");
    }
    int desc = strcmp(order, "desc") == 0;
    json_value *filter = json_obj_get(body, "filter");

    graph_node *nodes = NULL;
    size_t count = 0, cap = 0;
    for (size_t i = 0; i < ns->document_len; i++) {
        document_t *d = &ns->documents[i];
        if (!engine_filter_match(st, d, NULL, filter)) {
            continue;
        }
        if (count == cap) {
            size_t ncap = cap ? cap * 2 : 16;
            graph_node *list = realloc(nodes, ncap * sizeof(*list));
            if (!list) break;
            nodes = list;
            cap = ncap;
        }
        graph_node *n = &nodes[count++];
        memset(n, 0, sizeof(*n));
        n->id = wu_strdup(d->id);
        n->type = wu_strdup("document");
        n->label = wu_strdup(d->title ? d->title : "");
        n->created = wu_strdup(d->created_at ? d->created_at : "");
        n->content = wu_strdup(d->content ? d->content : "");
        n->doc_id = wu_strdup(d->id);
        json_value *j = json_new_object();
        json_obj_set(j, "id", json_new_string(d->id));
        json_obj_set(j, "type", json_new_string("document"));
        json_obj_set(j, "shape", json_new_string("rectangle"));
        json_obj_set(j, "label", json_new_string(d->title ? d->title : ""));
        json_obj_set(j, "documentId", json_new_string(d->id));
        json_obj_set(j, "metadata", d->metadata ? json_clone(d->metadata) : json_new_object());
        json_obj_set(j, "system", engine_system_json(d->created_at, d->updated_at));
        json_obj_set(j, "status", json_new_string(d->status ? d->status : "unknown"));
        json_obj_set(j, "version", json_new_number((double)d->version));
        json_obj_set(j, "isLatest", json_new_bool(1));
        json_obj_set(j, "cluster", json_new_string(d->group && d->group[0] ? d->group : "default"));
        n->node = j;
    }
    for (size_t i = 0; i < ns->memory_len; i++) {
        memory_t *m = &ns->memories[i];
        if (m->is_forgotten) {
            continue;
        }
        document_t *d = ns_find_doc(ns, m->document_id);
        if (!engine_filter_match(st, d, m, filter)) {
            continue;
        }
        if (count == cap) {
            size_t ncap = cap ? cap * 2 : 16;
            graph_node *list = realloc(nodes, ncap * sizeof(*list));
            if (!list) break;
            nodes = list;
            cap = ncap;
        }
        graph_node *n = &nodes[count++];
        memset(n, 0, sizeof(*n));
        n->id = wu_strdup(m->id);
        n->type = wu_strdup("memory");
        n->label = wu_strdup(m->memory ? m->memory : "");
        n->created = wu_strdup(m->created_at ? m->created_at : "");
        n->content = wu_strdup(m->memory ? m->memory : "");
        n->doc_id = wu_strdup(m->document_id);
        json_value *j = json_new_object();
        json_obj_set(j, "id", json_new_string(m->id));
        json_obj_set(j, "type", json_new_string("memory"));
        json_obj_set(j, "shape", json_new_string("hexagon"));
        json_obj_set(j, "label", json_new_string(m->memory ? m->memory : ""));
        json_obj_set(j, "documentId", json_new_string(m->document_id));
        json_obj_set(j, "metadata", m->metadata ? json_clone(m->metadata) : json_new_object());
        json_obj_set(j, "system", engine_system_json(m->created_at, m->updated_at));
        json_obj_set(j, "version", json_new_number((double)m->version));
        json_obj_set(j, "isLatest", json_new_bool(m->is_latest));
        json_obj_set(j, "isInference", json_new_bool(m->is_inference));
        json_obj_set(j, "isStatic", json_new_bool(m->is_static));
        json_obj_set(j, "cluster", json_new_string(d && d->group && d->group[0] ? d->group : "default"));
        n->node = j;
    }
    if (count > 1) {
        graph_nodes_sort(nodes, count, sort, desc);
    }
    for (size_t i = 0; i < count; i++) {
        nodes[i].index = i;
    }

    graph_edge *edges = NULL;
    size_t edge_count = 0, edge_cap = 0;
    for (size_t i = 0; i < count; i++) {
        if (strcmp(nodes[i].type, "document") != 0) continue;
        for (size_t j = i + 1; j < count; j++) {
            if (strcmp(nodes[j].type, "document") != 0) continue;
            size_t key = wu_token_set_overlap(nodes[i].content, nodes[j].content);
            double sim = (double)key / 1000.0;
            if (sim < 0.15) {
                continue;
            }
            if (edge_count == edge_cap) {
                size_t ncap = edge_cap ? edge_cap * 2 : 32;
                graph_edge *list = realloc(edges, ncap * sizeof(*list));
                if (!list) break;
                edges = list;
                edge_cap = ncap;
            }
            graph_edge *e = &edges[edge_count++];
            memset(e, 0, sizeof(*e));
            const char *lo = nodes[i].id;
            const char *hi_id = nodes[j].id;
            if (strcmp(lo, hi_id) > 0) {
                const char *tmp = lo;
                lo = hi_id;
                hi_id = tmp;
            }
            char *eid = malloc(strlen(lo) + strlen(hi_id) + 8);
            if (eid) {
                sprintf(eid, "sim_%s_%s", lo, hi_id);
            } else {
                eid = wu_strdup("sim");
            }
            e->id = eid;
            e->source = wu_strdup(lo);
            e->target = wu_strdup(hi_id);
            e->type = wu_strdup("similarity");
            e->similarity = sim;
            e->hi = nodes[i].index > nodes[j].index ? nodes[i].index : nodes[j].index;
        }
    }
    for (size_t i = 0; i < ns->memory_len; i++) {
        memory_t *m = &ns->memories[i];
        if (m->is_forgotten || !m->parent_id) {
            continue;
        }
        int si = find_node_index(nodes, count, m->id);
        int ti = find_node_index(nodes, count, m->parent_id);
        if (si < 0 || ti < 0) {
            continue;
        }
        if (edge_count == edge_cap) {
            size_t ncap = edge_cap ? edge_cap * 2 : 32;
            graph_edge *list = realloc(edges, ncap * sizeof(*list));
            if (!list) break;
            edges = list;
            edge_cap = ncap;
        }
        graph_edge *e = &edges[edge_count++];
        memset(e, 0, sizeof(*e));
        char eid[160];
        snprintf(eid, sizeof(eid), "ver_%s_%s", m->id, m->parent_id);
        e->id = wu_strdup(eid);
        e->source = wu_strdup(m->id);
        e->target = wu_strdup(m->parent_id);
        e->type = wu_strdup("version");
        e->relation = wu_strdup(m->relation ? m->relation : "updates");
        e->similarity = 0.0;
        e->hi = (size_t)(si > ti ? si : ti);
    }
    if (edge_count > 1) {
        qsort(edges, edge_count, sizeof(*edges), edge_cmp_desc);
    }

    size_t page_count = count - offset;
    if (offset > count) {
        offset = count;
        page_count = 0;
    }
    if (page_count > (size_t)limit) {
        page_count = (size_t)limit;
    }
    json_value *nodes_out = json_new_array();
    for (size_t i = offset; i < offset + page_count; i++) {
        json_array_push(nodes_out, nodes[i].node);
        nodes[i].node = NULL;
    }
    json_value *edges_out = json_new_array();
    for (size_t i = 0; i < edge_count; i++) {
        graph_edge *e = &edges[i];
        if (e->hi < offset || e->hi >= offset + page_count) {
            continue;
        }
        json_value *o = json_new_object();
        json_obj_set(o, "id", json_new_string(e->id));
        json_obj_set(o, "source", json_new_string(e->source));
        json_obj_set(o, "target", json_new_string(e->target));
        json_obj_set(o, "type", json_new_string(e->type));
        if (strcmp(e->type, "similarity") == 0) {
            json_obj_set(o, "similarity", json_new_number(e->similarity));
        }
        if (e->relation) {
            json_obj_set(o, "relation", json_new_string(e->relation));
        }
        json_array_push(edges_out, o);
    }

    size_t more = offset + page_count;
    json_value *resp = json_new_object();
    json_obj_set(resp, "nodes", nodes_out);
    json_obj_set(resp, "edges", edges_out);
    if (more < count) {
        char next[32];
        snprintf(next, sizeof(next), "%zu", more);
        json_obj_set(resp, "nextCursor", json_new_string(next));
    } else {
        json_obj_set(resp, "nextCursor", json_new_null());
    }

    for (size_t i = 0; i < count; i++) {
        graph_node_free(&nodes[i]);
    }
    free(nodes);
    for (size_t i = 0; i < edge_count; i++) {
        free(edges[i].id);
        free(edges[i].source);
        free(edges[i].target);
        free(edges[i].type);
        free(edges[i].relation);
    }
    free(edges);
    *status = 200;
    return resp;
}

json_value *engine_memory_counts(store_t *st, const char *ns_name, const json_value *body,
                                 int *status, char **err)
{
    char *verr = NULL;
    if (validate_memory_counts(body, &verr) != 0) {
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
    json_value *counts = json_new_object();
    for (size_t k = 0; k < ids->u.array.len; k++) {
        const char *id = ids->u.array.items[k]->u.string.value;
        int c = 0;
        for (size_t i = 0; i < ns->memory_len; i++) {
            if (strcmp(ns->memories[i].document_id, id) == 0) {
                c++;
            }
        }
        json_obj_set(counts, id, json_new_number((double)c));
    }
    json_value *resp = json_new_object();
    json_obj_set(resp, "counts", counts);
    *status = 200;
    return resp;
}
