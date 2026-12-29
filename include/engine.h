#ifndef WUBU_ENGINE_H
#define WUBU_ENGINE_H

#include "store.h"

json_value *engine_error(int status, const char *code, const char *message);

void engine_poll_document(store_t *st, namespace_t *ns, document_t *doc);
int engine_is_document_ready(const document_t *doc);

json_value *engine_ingest_document(store_t *st, const char *ns_name, const json_value *body,
                                   const char *file_name, int is_file, int *status, char **err);
json_value *engine_ingest_batch(store_t *st, const char *ns_name, const json_value *body,
                                int *status, char **err);
json_value *engine_get_document(store_t *st, const char *ns_name, const char *id,
                                const char *include, int *status, char **err);
json_value *engine_patch_document(store_t *st, const char *ns_name, const char *id,
                                  const json_value *body, int *status, char **err);
json_value *engine_file_update(store_t *st, const char *ns_name, const char *id,
                               const char *content, const char *filename,
                               int *status, char **err);
json_value *engine_delete_documents(store_t *st, const char *ns_name, const json_value *body,
                                    int *status, char **err);

json_value *engine_search(store_t *st, const char *ns_name, const json_value *body,
                          const char *reference_date, int *status, char **err);
json_value *engine_profile(store_t *st, const char *ns_name, const json_value *body,
                           int *status, char **err);
json_value *engine_buckets_get(store_t *st, const char *ns_name, int *status, char **err);
json_value *engine_buckets_put(store_t *st, const char *ns_name, const json_value *body,
                               int *status, char **err);
json_value *engine_buckets_delete(store_t *st, const char *ns_name, const json_value *body,
                                  int *status, char **err);
json_value *engine_list(store_t *st, const char *ns_name, const char *type,
                        const char *cursor, const char *page, const char *limit,
                        const char *sort, const char *order, const json_value *body,
                        int *status, char **err);
json_value *engine_memory_get(store_t *st, const char *ns_name, const char *id,
                              const char *include, const char *related_limit,
                              int *status, char **err);
json_value *engine_memories_delete(store_t *st, const char *ns_name, const json_value *body,
                                   int *status, char **err);
json_value *engine_memories_semantic_delete(store_t *st, const char *ns_name,
                                            const json_value *body, int *status, char **err);
json_value *engine_graph(store_t *st, const char *ns_name, const char *cursor,
                         const char *limit, const char *sort, const char *order,
                         const json_value *body, int *status, char **err);
json_value *engine_memory_counts(store_t *st, const char *ns_name, const json_value *body,
                                 int *status, char **err);

#endif
