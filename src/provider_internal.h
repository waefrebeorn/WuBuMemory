#ifndef WUBU_PROVIDER_INTERNAL_H
#define WUBU_PROVIDER_INTERNAL_H

#include "provider.h"
#include "json.h"
#include "ledger.h"
#include "transport.h"

typedef struct {
    server_t *owned_server;
    transport_t transport;
    ledger_t *ledger;
    const char *namespace_name;
    int max_attempts;
    int retry_delay_ms;
    int verbose;
    char settings_hash[65];
    char plan_hash[65];
} provider_ctx_t;

int provider_send(provider_ctx_t *ctx, const char *operation, const char *method,
                  const char *path, const char *const *header_names,
                  const char *const *header_values, int header_count,
                  const char *body, size_t body_len, transport_response_t *out,
                  int *attempts_used, char **err);
json_value *provider_read_json(const char *path, char **err);
int provider_write_json(const char *path, const json_value *v, char **err);
char *provider_plan_hash(const json_value *plan);
char *provider_settings_hash(const json_value *settings);
char *provider_build_content(const json_value *unit);
char *provider_build_doc_id(const json_value *unit);
double provider_token_f1(const char *pred, const char *expected);
int provider_compute_aggregate(const json_value *scores, double *out);
int provider_audit_ingest(const json_value *payload, const json_value *questions, char **err);

#endif
