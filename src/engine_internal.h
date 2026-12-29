#ifndef WUBU_ENGINE_INTERNAL_H
#define WUBU_ENGINE_INTERNAL_H

#include "engine.h"

json_value *engine_system_json(const char *created_at, const char *updated_at);
json_value *engine_chunk_json(const chunk_t *c);
json_value *engine_memory_json(const memory_t *m);
json_value *engine_document_json(namespace_t *ns, document_t *doc);
void engine_process_document(store_t *st, namespace_t *ns, document_t *doc);
int engine_include_has(const json_value *include, const char *key);
int engine_filter_match(store_t *st, const document_t *doc, const memory_t *mem,
                        const json_value *filter);
json_value *engine_memory_array_filtered(namespace_t *ns, const json_value *filter,
                                         int latest_only);
void engine_derive_id(const char *prefix, const char *a, const char *b, int version, char out[40]);
int engine_parse_int(const char *s, int def, int min, int max, int *out);
int engine_parse_offset(const char *s, size_t *out);
char *engine_make_summary(const char *content);
int engine_meta_bool(const json_value *metadata, const char *key);
const char *engine_meta_string(const json_value *metadata, const char *key);
int engine_poll_if_queued(store_t *st, namespace_t *ns, document_t *doc);

#endif
