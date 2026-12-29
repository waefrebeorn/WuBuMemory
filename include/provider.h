#ifndef WUBU_PROVIDER_H
#define WUBU_PROVIDER_H

#include <stddef.h>

typedef struct {
    const char *run_dir;
    const char *dataset_path;
    const char *base_url;
    const char *namespace_name;
    const char *ingest_from;
    const char *answers_from;
    const char *compare_dir;
    int max_attempts;
    int retry_delay_ms;
    int poll_max_attempts;
    int search_limit;
    int verbose;
} provider_options_t;

int provider_is_retryable_response(int http_status, const char *body, size_t len, int network_error);
int provider_run(const provider_options_t *opts, char **err);
int provider_verify_run(const char *run_dir, char **err);
int provider_rescore_run(const char *run_dir, char **err);

#endif
