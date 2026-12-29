#include "provider_internal.h"
#include "fileutil.h"
#include "sha256.h"
#include "strutil.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static void sleep_ms(int ms)
{
    if (ms <= 0) {
        return;
    }
    struct timespec ts;
    ts.tv_sec = ms / 1000;
    ts.tv_nsec = (long)(ms % 1000) * 1000000L;
    nanosleep(&ts, NULL);
}

int provider_is_retryable_response(int http_status, const char *body, size_t len, int network_error)
{
    if (network_error || http_status == 0) {
        return 1;
    }
    if (http_status == 408 || http_status == 425 || http_status == 429 ||
        (http_status >= 500 && http_status <= 599)) {
        return 1;
    }
    if (http_status >= 200 && http_status < 300) {
        if (!body || len == 0) {
            return 0;
        }
        char *perr = NULL;
        json_value *v = json_parse(body, len, &perr);
        free(perr);
        if (!v) {
            return 1;
        }
        int bad = 0;
        if (v->type == JSON_OBJECT) {
            json_value *e = json_obj_get(v, "error");
            if (e && e->type != JSON_NULL) {
                bad = 1;
            }
            json_value *ok = json_obj_get(v, "success");
            if (ok && ok->type == JSON_BOOL && !ok->u.boolean) {
                bad = 1;
            }
            json_value *st = json_obj_get(v, "status");
            if (st && st->type == JSON_STRING &&
                (strcmp(st->u.string.value, "failed") == 0 ||
                 strcmp(st->u.string.value, "error") == 0)) {
                bad = 1;
            }
        }
        json_free(v);
        return bad;
    }
    return 0;
}

static void log_http(provider_ctx_t *ctx, const char *event, const char *operation,
                     const char *method, const char *path,
                     const char *const *hn, const char *const *hv, int hc,
                     const char *body, size_t blen,
                     const transport_response_t *resp, int attempt)
{
    if (!ctx || !ctx->ledger) {
        return;
    }
    json_value *data = json_new_object();
    json_obj_set(data, "operation", json_new_string(operation));
    json_obj_set(data, "method", json_new_string(method));
    json_obj_set(data, "path", json_new_string(path));
    json_obj_set(data, "attempt", json_new_number((double)attempt));
    if (strcmp(event, "http_request") == 0) {
        json_value *hdr = json_new_object();
        for (int i = 0; i < hc; i++) {
            json_obj_set(hdr, hn[i], json_new_string(hv[i]));
        }
        json_obj_set(data, "headers", hdr);
        char *perr = NULL;
        json_value *parsed = (body && blen) ? json_parse(body, blen, &perr) : NULL;
        free(perr);
        if (parsed) {
            json_obj_set(data, "body", parsed);
        } else {
            json_obj_set(data, "body", json_new_string_len(body ? body : "", blen));
        }
    } else {
        json_obj_set(data, "status", json_new_number((double)resp->status));
        json_obj_set(data, "networkError", json_new_bool(resp->network_error));
        if (resp->error) {
            json_obj_set(data, "error", json_new_string(resp->error));
        }
        char *perr = NULL;
        json_value *parsed = (resp->body && resp->body_len)
                                 ? json_parse(resp->body, resp->body_len, &perr)
                                 : NULL;
        free(perr);
        if (parsed) {
            json_obj_set(data, "body", parsed);
        } else {
            json_obj_set(data, "body", json_new_string_len(resp->body ? resp->body : "", resp->body_len));
        }
    }
    ledger_append(ctx->ledger, event, data, NULL, NULL);
    json_free(data);
}

int provider_send(provider_ctx_t *ctx, const char *operation, const char *method,
                  const char *path, const char *const *header_names,
                  const char *const *header_values, int header_count,
                  const char *body, size_t body_len, transport_response_t *out,
                  int *attempts_used, char **err)
{
    int max_attempts = ctx->max_attempts > 0 ? ctx->max_attempts : 1;
    transport_response_t resp;
    memset(&resp, 0, sizeof(resp));
    for (int attempt = 1; attempt <= max_attempts; attempt++) {
        log_http(ctx, "http_request", operation, method, path, header_names, header_values,
                 header_count, body, body_len, NULL, attempt);
        resp = ctx->transport.send(ctx->transport.ctx, method, path, header_names,
                                   header_values, header_count, body, body_len);
        log_http(ctx, "http_response", operation, method, path, header_names, header_values,
                 header_count, body, body_len, &resp, attempt);
        int retryable = provider_is_retryable_response(resp.status, resp.body, resp.body_len,
                                                       resp.network_error);
        if (attempts_used) {
            *attempts_used = attempt;
        }
        if (retryable && attempt < max_attempts) {
            transport_response_free(&resp);
            sleep_ms(ctx->retry_delay_ms);
            continue;
        }
        *out = resp;
        if (retryable) {
            if (err) {
                *err = wu_strdup("provider request failed after deterministic retries");
            }
            return -1;
        }
        return 0;
    }
    if (err) {
        *err = wu_strdup("provider request failed");
    }
    return -1;
}

json_value *provider_read_json(const char *path, char **err)
{
    size_t len = 0;
    char *text = wu_read_file(path, &len, err);
    if (!text) {
        return NULL;
    }
    char *perr = NULL;
    json_value *v = json_parse(text, len, &perr);
    free(text);
    if (!v) {
        if (err) {
            char msg[512];
            snprintf(msg, sizeof(msg), "invalid JSON in %s: %s", path, perr ? perr : "parse error");
            *err = wu_strdup(msg);
        }
        free(perr);
        return NULL;
    }
    return v;
}

int provider_write_json(const char *path, const json_value *v, char **err)
{
    size_t len = 0;
    char *text = json_to_string(v, &len);
    if (!text) {
        if (err) *err = wu_strdup("serialization failed");
        return -1;
    }
    buf_t b;
    buf_init(&b);
    buf_append(&b, text, len);
    buf_append_char(&b, '\n');
    free(text);
    int rc = wu_write_file(path, b.data, b.len, err);
    buf_free(&b);
    return rc;
}

char *provider_plan_hash(const json_value *plan)
{
    json_value *core = json_new_object();
    json_value *units = json_obj_get(plan, "units");
    json_value *questions = json_obj_get(plan, "questions");
    json_obj_set(core, "units", units ? json_clone(units) : json_new_array());
    json_obj_set(core, "questions", questions ? json_clone(questions) : json_new_array());
    buf_t b;
    buf_init(&b);
    json_write_canonical(&b, core);
    char *hex = malloc(65);
    if (hex) {
        sha256_hex(b.data ? b.data : "", b.len, hex);
    }
    buf_free(&b);
    json_free(core);
    return hex;
}

char *provider_settings_hash(const json_value *settings)
{
    json_value *core = json_new_object();
    if (settings && settings->type == JSON_OBJECT) {
        for (size_t i = 0; i < settings->u.object.len; i++) {
            const char *key = settings->u.object.members[i].key;
            if (strcmp(key, "settingsHash") == 0) {
                continue;
            }
            json_obj_set(core, key, json_clone(settings->u.object.members[i].value));
        }
    }
    buf_t b;
    buf_init(&b);
    json_write_canonical(&b, core);
    char *hex = malloc(65);
    if (hex) {
        sha256_hex(b.data ? b.data : "", b.len, hex);
    }
    buf_free(&b);
    json_free(core);
    return hex;
}

char *provider_build_content(const json_value *unit)
{
    buf_t b;
    buf_init(&b);
    json_value *messages = json_obj_get(unit, "messages");
    if (messages && messages->type == JSON_ARRAY) {
        for (size_t i = 0; i < messages->u.array.len; i++) {
            json_value *m = messages->u.array.items[i];
            if (m->type != JSON_OBJECT) {
                continue;
            }
            const char *role = json_obj_get_str(m, "role", "user");
            const char *content = json_obj_get_str(m, "content", "");
            buf_append_str(&b, role);
            buf_append_str(&b, ": ");
            buf_append_str(&b, content);
            buf_append_char(&b, '\n');
        }
    } else {
        const char *content = json_obj_get_str(unit, "content", "");
        buf_append_str(&b, content);
    }
    char *out = buf_detach(&b, NULL);
    if (out) {
        wu_trim(out);
    }
    return out ? out : wu_strdup("");
}

char *provider_build_doc_id(const json_value *unit)
{
    char *content = provider_build_content(unit);
    const char *date = json_obj_get_str(unit, "date", "");
    buf_t seed;
    buf_init(&seed);
    buf_append_str(&seed, "wubumemory-doc:");
    buf_append_str(&seed, content);
    buf_append_char(&seed, ':');
    buf_append_str(&seed, date);
    char hex[65];
    sha256_hex(seed.data ? seed.data : "", seed.len, hex);
    buf_free(&seed);
    free(content);
    char *out = malloc(24);
    if (out) {
        snprintf(out, 24, "doc_%.16s", hex);
    }
    return out;
}

#define F1_MAX_TOKENS 512
#define F1_TOKEN_LEN 32

static size_t f1_tokenize(const char *s, char out[F1_MAX_TOKENS][F1_TOKEN_LEN])
{
    size_t n = 0;
    if (!s) {
        return 0;
    }
    const char *p = s;
    while (*p && n < F1_MAX_TOKENS) {
        while (*p && !isalnum((unsigned char)*p)) p++;
        if (!*p) break;
        size_t len = 0;
        while (*p && isalnum((unsigned char)*p)) {
            if (len < F1_TOKEN_LEN - 1) {
                out[n][len++] = (char)tolower((unsigned char)*p);
            }
            p++;
        }
        out[n][len] = '\0';
        if (len) n++;
    }
    return n;
}

double provider_token_f1(const char *pred, const char *expected)
{
    char tp[F1_MAX_TOKENS][F1_TOKEN_LEN];
    char te[F1_MAX_TOKENS][F1_TOKEN_LEN];
    size_t np = f1_tokenize(pred, tp);
    size_t ne = f1_tokenize(expected, te);
    if (np == 0 && ne == 0) {
        return 1.0;
    }
    if (np == 0 || ne == 0) {
        return 0.0;
    }
    unsigned char used[F1_MAX_TOKENS];
    memset(used, 0, sizeof(used));
    size_t inter = 0;
    for (size_t i = 0; i < np; i++) {
        for (size_t j = 0; j < ne; j++) {
            if (!used[j] && strcmp(tp[i], te[j]) == 0) {
                used[j] = 1;
                inter++;
                break;
            }
        }
    }
    double prec = (double)inter / (double)np;
    double rec = (double)inter / (double)ne;
    if (prec + rec == 0.0) {
        return 0.0;
    }
    return 2.0 * prec * rec / (prec + rec);
}

int provider_compute_aggregate(const json_value *scores, double *out)
{
    json_value *per = json_obj_get(scores, "perQuestion");
    if (!per || per->type != JSON_ARRAY) {
        return -1;
    }
    double sum = 0.0;
    int count = 0;
    for (size_t i = 0; i < per->u.array.len; i++) {
        json_value *item = per->u.array.items[i];
        json_value *s = json_obj_get(item, "score");
        if (s && s->type == JSON_NUMBER) {
            sum += s->u.number;
            count++;
        }
    }
    *out = count ? sum / (double)count : 0.0;
    return 0;
}

int provider_audit_ingest(const json_value *payload, const json_value *questions, char **err)
{
    static const char *const forbidden[] = {
        "answer", "expected", "label", "question", "questionId", "unitId",
        "isAnswer", "referenceAnswer"
    };
    if (!payload || payload->type != JSON_OBJECT) {
        if (err) *err = wu_strdup("ingest payload must be an object");
        return -1;
    }
    for (size_t i = 0; i < sizeof(forbidden) / sizeof(forbidden[0]); i++) {
        if (json_obj_has(payload, forbidden[i])) {
            if (err) {
                char msg[128];
                snprintf(msg, sizeof(msg), "dataset label field present in ingest payload: %s", forbidden[i]);
                *err = wu_strdup(msg);
            }
            return -1;
        }
    }
    buf_t b;
    buf_init(&b);
    json_write_canonical(&b, payload);
    int bad = 0;
    if (questions && questions->type == JSON_ARRAY) {
        for (size_t i = 0; i < questions->u.array.len; i++) {
            const char *exp = json_obj_get_str(questions->u.array.items[i], "expected", NULL);
            if (exp && strlen(exp) >= 8 && b.data && strstr(b.data, exp)) {
                bad = 1;
                break;
            }
        }
    }
    buf_free(&b);
    if (bad) {
        if (err) *err = wu_strdup("expected answer leaked into ingest payload");
        return -1;
    }
    return 0;
}
