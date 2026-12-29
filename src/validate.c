#include "validate.h"
#include "date.h"
#include "strutil.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void set_err(char **err, const char *fmt, ...)
{
    if (!err || *err) {
        return;
    }
    char msg[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof(msg), fmt, ap);
    va_end(ap);
    *err = wu_strdup(msg);
}

static int in_list(const char *key, const char *const *list, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        if (strcmp(key, list[i]) == 0) {
            return 1;
        }
    }
    return 0;
}

int validate_object_fields(const json_value *obj,
                           const char *const *allowed, size_t allowed_n,
                           const char *const *required, size_t required_n,
                           char **err)
{
    if (!obj || obj->type != JSON_OBJECT) {
        set_err(err, "request body must be a JSON object");
        return -1;
    }
    for (size_t i = 0; i < obj->u.object.len; i++) {
        const char *key = obj->u.object.members[i].key;
        if (!in_list(key, allowed, allowed_n)) {
            set_err(err, "unknown field: %s", key);
            return -1;
        }
    }
    for (size_t i = 0; i < required_n; i++) {
        if (!json_obj_has(obj, required[i]) || json_obj_get(obj, required[i])->type == JSON_NULL) {
            set_err(err, "missing required field: %s", required[i]);
            return -1;
        }
    }
    return 0;
}

static int optional_string(const json_value *obj, const char *key, char **err)
{
    json_value *v = json_obj_get(obj, key);
    if (v && v->type != JSON_NULL && v->type != JSON_STRING) {
        set_err(err, "invalid type for field: %s", key);
        return -1;
    }
    return 0;
}

static int required_string(const json_value *obj, const char *key, char **err)
{
    json_value *v = json_obj_get(obj, key);
    if (!v || v->type != JSON_STRING) {
        set_err(err, "invalid type for field: %s", key);
        return -1;
    }
    return 0;
}

static int optional_object(const json_value *obj, const char *key, char **err)
{
    json_value *v = json_obj_get(obj, key);
    if (v && v->type != JSON_NULL && v->type != JSON_OBJECT) {
        set_err(err, "invalid type for field: %s", key);
        return -1;
    }
    return 0;
}

static int optional_bool(const json_value *obj, const char *key, char **err)
{
    json_value *v = json_obj_get(obj, key);
    if (v && v->type != JSON_NULL && v->type != JSON_BOOL) {
        set_err(err, "invalid type for field: %s", key);
        return -1;
    }
    return 0;
}

static int number_field(const json_value *obj, const char *key, double min, double max,
                        int required, char **err)
{
    json_value *v = json_obj_get(obj, key);
    if (!v || v->type == JSON_NULL) {
        return 0;
    }
    if (v->type != JSON_NUMBER) {
        set_err(err, "invalid type for field: %s", key);
        return -1;
    }
    if (v->u.number < min || v->u.number > max) {
        set_err(err, "out of range for field: %s", key);
        return -1;
    }
    (void)required;
    return 0;
}

static int enum_field(const json_value *obj, const char *key, const char *const *values,
                      size_t n, char **err)
{
    json_value *v = json_obj_get(obj, key);
    if (!v || v->type == JSON_NULL) {
        return 0;
    }
    if (v->type != JSON_STRING) {
        set_err(err, "invalid type for field: %s", key);
        return -1;
    }
    for (size_t i = 0; i < n; i++) {
        if (strcmp(v->u.string.value, values[i]) == 0) {
            return 0;
        }
    }
    set_err(err, "invalid value for field: %s", key);
    return -1;
}

int validate_document_create(const json_value *obj, char **err)
{
    static const char *const allowed[] = {
        "content", "id", "supportingContext", "metadata", "group", "date", "taskType", "dreaming"
    };
    static const char *const required[] = {"content"};
    static const char *const task_types[] = {"memory", "superrag"};
    static const char *const dreamings[] = {"dynamic", "instant"};
    if (validate_object_fields(obj, allowed, sizeof(allowed) / sizeof(allowed[0]),
                               required, sizeof(required) / sizeof(required[0]), err) != 0) {
        return -1;
    }
    if (required_string(obj, "content", err) != 0 ||
        optional_string(obj, "id", err) != 0 ||
        optional_string(obj, "supportingContext", err) != 0 ||
        optional_object(obj, "metadata", err) != 0 ||
        optional_string(obj, "group", err) != 0 ||
        optional_string(obj, "date", err) != 0) {
        return -1;
    }
    json_value *date = json_obj_get(obj, "date");
    if (date && date->type == JSON_STRING && !date_is_iso8601(date->u.string.value)) {
        set_err(err, "invalid ISO8601 date in field: date");
        return -1;
    }
    if (enum_field(obj, "taskType", task_types, 2, err) != 0 ||
        enum_field(obj, "dreaming", dreamings, 2, err) != 0) {
        return -1;
    }
    return 0;
}

int validate_document_patch(const json_value *obj, char **err)
{
    static const char *const allowed[] = {
        "content", "supportingContext", "metadata", "group", "date", "taskType", "dreaming"
    };
    static const char *const task_types[] = {"memory", "superrag"};
    static const char *const dreamings[] = {"dynamic", "instant"};
    if (validate_object_fields(obj, allowed, sizeof(allowed) / sizeof(allowed[0]), NULL, 0, err) != 0) {
        return -1;
    }
    if (optional_string(obj, "content", err) != 0 ||
        optional_string(obj, "supportingContext", err) != 0 ||
        optional_object(obj, "metadata", err) != 0 ||
        optional_string(obj, "group", err) != 0 ||
        optional_string(obj, "date", err) != 0) {
        return -1;
    }
    json_value *date = json_obj_get(obj, "date");
    if (date && date->type == JSON_STRING && !date_is_iso8601(date->u.string.value)) {
        set_err(err, "invalid ISO8601 date in field: date");
        return -1;
    }
    if (enum_field(obj, "taskType", task_types, 2, err) != 0 ||
        enum_field(obj, "dreaming", dreamings, 2, err) != 0) {
        return -1;
    }
    return 0;
}

int validate_document_batch(const json_value *obj, char **err)
{
    static const char *const allowed[] = {"documents", "taskType", "dreaming"};
    static const char *const required[] = {"documents"};
    static const char *const task_types[] = {"memory", "superrag"};
    static const char *const dreamings[] = {"dynamic", "instant"};
    if (validate_object_fields(obj, allowed, sizeof(allowed) / sizeof(allowed[0]),
                               required, sizeof(required) / sizeof(required[0]), err) != 0) {
        return -1;
    }
    json_value *docs = json_obj_get(obj, "documents");
    if (!docs || docs->type != JSON_ARRAY) {
        set_err(err, "invalid type for field: documents");
        return -1;
    }
    if (docs->u.array.len == 0) {
        set_err(err, "documents must not be empty");
        return -1;
    }
    if (docs->u.array.len > 10000) {
        set_err(err, "too many documents in batch");
        return -1;
    }
    for (size_t i = 0; i < docs->u.array.len; i++) {
        if (validate_document_create(docs->u.array.items[i], err) != 0) {
            return -1;
        }
    }
    if (enum_field(obj, "taskType", task_types, 2, err) != 0 ||
        enum_field(obj, "dreaming", dreamings, 2, err) != 0) {
        return -1;
    }
    return 0;
}

int validate_search_request(const json_value *obj, char **err)
{
    static const char *const allowed[] = {
        "query", "filter", "searchMode", "limit", "include", "threshold", "rerank", "rewriteQuery"
    };
    static const char *const required[] = {"query"};
    static const char *const modes[] = {"chunks", "memories", "hybrid"};
    if (validate_object_fields(obj, allowed, sizeof(allowed) / sizeof(allowed[0]),
                               required, sizeof(required) / sizeof(required[0]), err) != 0) {
        return -1;
    }
    if (required_string(obj, "query", err) != 0 ||
        optional_object(obj, "filter", err) != 0 ||
        optional_bool(obj, "rerank", err) != 0 ||
        optional_bool(obj, "rewriteQuery", err) != 0 ||
        enum_field(obj, "searchMode", modes, 3, err) != 0 ||
        number_field(obj, "limit", 1, 100, 0, err) != 0 ||
        number_field(obj, "threshold", 0, 1, 0, err) != 0) {
        return -1;
    }
    json_value *include = json_obj_get(obj, "include");
    if (include && include->type != JSON_NULL &&
        include->type != JSON_OBJECT && include->type != JSON_ARRAY) {
        set_err(err, "invalid type for field: include");
        return -1;
    }
    return 0;
}

int validate_buckets_array(const json_value *arr, char **err)
{
    static const char *const allowed[] = {"name", "description", "filter"};
    static const char *const required[] = {"name"};
    if (!arr || arr->type != JSON_ARRAY) {
        set_err(err, "buckets must be an array");
        return -1;
    }
    if (arr->u.array.len > 64) {
        set_err(err, "too many buckets");
        return -1;
    }
    for (size_t i = 0; i < arr->u.array.len; i++) {
        json_value *b = arr->u.array.items[i];
        if (validate_object_fields(b, allowed, sizeof(allowed) / sizeof(allowed[0]),
                                   required, sizeof(required) / sizeof(required[0]), err) != 0) {
            return -1;
        }
        if (required_string(b, "name", err) != 0 ||
            optional_string(b, "description", err) != 0 ||
            optional_object(b, "filter", err) != 0) {
            return -1;
        }
        const char *name = json_obj_get_str(b, "name", "");
        if (!*name) {
            set_err(err, "bucket name must not be empty");
            return -1;
        }
    }
    return 0;
}

int validate_profile_request(const json_value *obj, char **err)
{
    static const char *const allowed[] = {"filter", "buckets"};
    if (validate_object_fields(obj, allowed, sizeof(allowed) / sizeof(allowed[0]), NULL, 0, err) != 0) {
        return -1;
    }
    if (optional_object(obj, "filter", err) != 0) {
        return -1;
    }
    json_value *buckets = json_obj_get(obj, "buckets");
    if (buckets && buckets->type != JSON_NULL) {
        return validate_buckets_array(buckets, err);
    }
    return 0;
}

int validate_buckets_body(const json_value *obj, char **err)
{
    static const char *const allowed[] = {"buckets"};
    static const char *const required[] = {"buckets"};
    if (validate_object_fields(obj, allowed, sizeof(allowed) / sizeof(allowed[0]),
                               required, sizeof(required) / sizeof(required[0]), err) != 0) {
        return -1;
    }
    return validate_buckets_array(json_obj_get(obj, "buckets"), err);
}

int validate_ids_body(const json_value *obj, char **err)
{
    static const char *const allowed[] = {"ids"};
    static const char *const required[] = {"ids"};
    if (validate_object_fields(obj, allowed, sizeof(allowed) / sizeof(allowed[0]),
                               required, sizeof(required) / sizeof(required[0]), err) != 0) {
        return -1;
    }
    json_value *ids = json_obj_get(obj, "ids");
    if (!ids || ids->type != JSON_ARRAY) {
        set_err(err, "ids must be an array");
        return -1;
    }
    if (ids->u.array.len > 10000) {
        set_err(err, "too many ids");
        return -1;
    }
    for (size_t i = 0; i < ids->u.array.len; i++) {
        if (ids->u.array.items[i]->type != JSON_STRING) {
            set_err(err, "ids must contain strings");
            return -1;
        }
    }
    return 0;
}

int validate_semantic_delete(const json_value *obj, char **err)
{
    static const char *const allowed[] = {"query", "dryRun"};
    static const char *const required[] = {"query", "dryRun"};
    if (validate_object_fields(obj, allowed, sizeof(allowed) / sizeof(allowed[0]),
                               required, sizeof(required) / sizeof(required[0]), err) != 0) {
        return -1;
    }
    if (required_string(obj, "query", err) != 0) {
        return -1;
    }
    json_value *dry = json_obj_get(obj, "dryRun");
    if (!dry || dry->type != JSON_BOOL) {
        set_err(err, "invalid type for field: dryRun");
        return -1;
    }
    return 0;
}

int validate_graph_request(const json_value *obj, char **err)
{
    static const char *const allowed[] = {"filter", "sort", "order"};
    static const char *const sorts[] = {"createdAt", "id", "type", "label"};
    static const char *const orders[] = {"asc", "desc"};
    if (validate_object_fields(obj, allowed, sizeof(allowed) / sizeof(allowed[0]), NULL, 0, err) != 0) {
        return -1;
    }
    if (optional_object(obj, "filter", err) != 0 ||
        enum_field(obj, "sort", sorts, 4, err) != 0 ||
        enum_field(obj, "order", orders, 2, err) != 0) {
        return -1;
    }
    return 0;
}

int validate_list_request(const json_value *obj, char **err)
{
    static const char *const allowed[] = {"filter", "include"};
    if (validate_object_fields(obj, allowed, sizeof(allowed) / sizeof(allowed[0]), NULL, 0, err) != 0) {
        return -1;
    }
    if (optional_object(obj, "filter", err) != 0) {
        return -1;
    }
    json_value *include = json_obj_get(obj, "include");
    if (include && include->type != JSON_NULL &&
        include->type != JSON_OBJECT && include->type != JSON_ARRAY) {
        set_err(err, "invalid type for field: include");
        return -1;
    }
    return 0;
}

int validate_connector_create(const json_value *obj, char **err)
{
    static const char *const allowed[] = {"provider", "redirectUrl", "documentLimit", "config"};
    static const char *const required[] = {"provider"};
    if (validate_object_fields(obj, allowed, sizeof(allowed) / sizeof(allowed[0]),
                               required, sizeof(required) / sizeof(required[0]), err) != 0) {
        return -1;
    }
    if (required_string(obj, "provider", err) != 0 ||
        optional_string(obj, "redirectUrl", err) != 0 ||
        optional_object(obj, "config", err) != 0 ||
        number_field(obj, "documentLimit", 0, 1000000000.0, 0, err) != 0) {
        return -1;
    }
    const char *provider = json_obj_get_str(obj, "provider", "");
    if (!*provider) {
        set_err(err, "provider must not be empty");
        return -1;
    }
    return 0;
}

int validate_connector_patch(const json_value *obj, char **err)
{
    static const char *const allowed[] = {"selection", "documentLimit"};
    if (validate_object_fields(obj, allowed, sizeof(allowed) / sizeof(allowed[0]), NULL, 0, err) != 0) {
        return -1;
    }
    if (optional_object(obj, "selection", err) != 0 ||
        number_field(obj, "documentLimit", 0, 1000000000.0, 0, err) != 0) {
        return -1;
    }
    return 0;
}

int validate_organization_patch(const json_value *obj, char **err)
{
    static const char *const allowed[] = {"organizationalContext"};
    static const char *const required[] = {"organizationalContext"};
    if (validate_object_fields(obj, allowed, sizeof(allowed) / sizeof(allowed[0]),
                               required, sizeof(required) / sizeof(required[0]), err) != 0) {
        return -1;
    }
    return required_string(obj, "organizationalContext", err);
}

int validate_feedback(const json_value *obj, char **err)
{
    static const char *const allowed[] = {
        "type", "title", "description", "endpoint", "requestId",
        "expected", "actual", "client", "contactEmail"
    };
    static const char *const required[] = {"type", "title", "description"};
    if (validate_object_fields(obj, allowed, sizeof(allowed) / sizeof(allowed[0]),
                               required, sizeof(required) / sizeof(required[0]), err) != 0) {
        return -1;
    }
    if (required_string(obj, "type", err) != 0 ||
        required_string(obj, "title", err) != 0 ||
        required_string(obj, "description", err) != 0 ||
        optional_string(obj, "endpoint", err) != 0 ||
        optional_string(obj, "requestId", err) != 0 ||
        optional_string(obj, "expected", err) != 0 ||
        optional_string(obj, "actual", err) != 0 ||
        optional_string(obj, "client", err) != 0 ||
        optional_string(obj, "contactEmail", err) != 0) {
        return -1;
    }
    return 0;
}

int validate_memory_counts(const json_value *obj, char **err)
{
    return validate_ids_body(obj, err);
}
