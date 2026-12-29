#ifndef WUBU_VALIDATE_H
#define WUBU_VALIDATE_H

#include "json.h"

int validate_object_fields(const json_value *obj,
                           const char *const *allowed, size_t allowed_n,
                           const char *const *required, size_t required_n,
                           char **err);

int validate_document_create(const json_value *obj, char **err);
int validate_document_patch(const json_value *obj, char **err);
int validate_document_batch(const json_value *obj, char **err);
int validate_search_request(const json_value *obj, char **err);
int validate_profile_request(const json_value *obj, char **err);
int validate_buckets_body(const json_value *obj, char **err);
int validate_ids_body(const json_value *obj, char **err);
int validate_semantic_delete(const json_value *obj, char **err);
int validate_graph_request(const json_value *obj, char **err);
int validate_list_request(const json_value *obj, char **err);
int validate_connector_create(const json_value *obj, char **err);
int validate_connector_patch(const json_value *obj, char **err);
int validate_organization_patch(const json_value *obj, char **err);
int validate_feedback(const json_value *obj, char **err);
int validate_memory_counts(const json_value *obj, char **err);
int validate_buckets_array(const json_value *arr, char **err);

#endif
