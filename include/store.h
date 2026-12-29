#ifndef WUBU_STORE_H
#define WUBU_STORE_H

#include <stddef.h>
#include "json.h"

typedef struct {
    int version;
    char *content;
    char *created_at;
} doc_history_t;

typedef struct {
    char *id;
    char *document_id;
    char *content;
    int index;
    char *created_at;
    json_value *metadata;
} chunk_t;

typedef struct {
    char *id;
    char *document_id;
    char *memory;
    json_value *metadata;
    int is_static;
    int is_inference;
    int is_latest;
    int is_forgotten;
    int version;
    char *relation;
    char *parent_id;
    double similarity;
    char *created_at;
    char *updated_at;
} memory_t;

typedef struct {
    char *id;
    char *title;
    char *type;
    char *content;
    char *summary;
    char *task_type;
    char *dreaming;
    char *status;
    char *dreaming_status;
    char *group;
    char *date;
    char *supporting_context;
    json_value *metadata;
    char *created_at;
    char *updated_at;
    int version;
    doc_history_t *history;
    size_t history_len;
    size_t history_cap;
    chunk_t *chunks;
    size_t chunk_len;
    size_t chunk_cap;
} document_t;

typedef struct {
    char *name;
    char *description;
    json_value *filter;
    char *created_at;
} bucket_t;

typedef struct {
    char *id;
    char *provider;
    char *namespace_name;
    char *authorization;
    json_value *account;
    json_value *capabilities;
    json_value *config;
    json_value *selection;
    long long document_limit;
    long long document_count;
    json_value *latest_run;
    char *created_at;
    char *updated_at;
} connector_t;

typedef struct {
    char *name;
    char *supporting_context;
    char *created_at;
    char *updated_at;
    document_t *documents;
    size_t document_len;
    size_t document_cap;
    memory_t *memories;
    size_t memory_len;
    size_t memory_cap;
    bucket_t *buckets;
    size_t bucket_len;
    size_t bucket_cap;
    connector_t *connectors;
    size_t connector_len;
    size_t connector_cap;
} namespace_t;

typedef struct {
    namespace_t *namespaces;
    size_t len;
    size_t cap;
    char *organizational_context;
    json_value *connector_credentials;
    char *created_at;
    char fixed_now[32];
} store_t;

store_t *store_new(void);
void store_free(store_t *st);
void store_now(store_t *st, char out[32]);
namespace_t *store_find_ns(store_t *st, const char *name);
namespace_t *store_get_or_create_ns(store_t *st, const char *name);
int store_remove_ns(store_t *st, const char *name);
void ns_touch(namespace_t *ns, store_t *st);

document_t *ns_find_doc(namespace_t *ns, const char *id);
document_t *ns_append_doc(namespace_t *ns);
void ns_remove_doc_at(namespace_t *ns, size_t idx);
void doc_add_history(document_t *doc, const char *content, const char *created_at, int version);
void doc_clear_chunks(document_t *doc);

memory_t *ns_find_mem(namespace_t *ns, const char *id);
memory_t *ns_append_mem(namespace_t *ns);
void ns_remove_mem_at(namespace_t *ns, size_t idx);

bucket_t *ns_find_bucket(namespace_t *ns, const char *name);
bucket_t *ns_add_bucket(namespace_t *ns);

connector_t *ns_find_connector(namespace_t *ns, const char *id);
connector_t *ns_append_connector(namespace_t *ns);

#endif
