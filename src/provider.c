#include "provider_internal.h"
#include "date.h"
#include "engine.h"
#include "fileutil.h"
#include "sha256.h"
#include "strutil.h"
#include "validate.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#define READER_PROMPT_ID "wubumemory-memorybench-reader-v1"
#define READER_PROMPT \
    "You are a memory reader. Answer the question using only the provided memory contexts. " \
    "If the contexts do not contain the answer, produce an empty answer. " \
    "Do not use outside knowledge."

static int file_exists(const char *path)
{
    struct stat st;
    return stat(path, &st) == 0;
}

static int set_path(const char *dir, const char *name, char *out, size_t cap)
{
    return wu_path_join(dir, name, out, cap);
}

static int get_int_setting(const json_value *settings, const char *key, int def)
{
    json_value *v = json_obj_get(settings, key);
    if (v && v->type == JSON_NUMBER) {
        return (int)v->u.number;
    }
    return def;
}

static json_value *make_settings(const provider_options_t *opts)
{
    json_value *s = json_new_object();
    json_obj_set(s, "searchMode", json_new_string("hybrid"));
    json_obj_set(s, "limit", json_new_number((double)(opts->search_limit > 0 ? opts->search_limit : 10)));
    json_obj_set(s, "retryMaxAttempts", json_new_number((double)(opts->max_attempts > 0 ? opts->max_attempts : 3)));
    json_obj_set(s, "retryDelayMs", json_new_number((double)(opts->retry_delay_ms > 0 ? opts->retry_delay_ms : 0)));
    json_obj_set(s, "pollMaxAttempts", json_new_number((double)(opts->poll_max_attempts > 0 ? opts->poll_max_attempts : 50)));
    json_obj_set(s, "ingestFrom", json_new_string(opts->ingest_from ? opts->ingest_from : ""));
    json_obj_set(s, "answersFrom", json_new_string(opts->answers_from ? opts->answers_from : ""));
    json_obj_set(s, "readerPromptId", json_new_string(READER_PROMPT_ID));
    json_obj_set(s, "readerPrompt", json_new_string(READER_PROMPT));
    return s;
}

static json_value *build_plan_from_dataset(const json_value *dataset, const char *settings_hash,
                                           char **err)
{
    if (!dataset || dataset->type != JSON_OBJECT) {
        *err = wu_strdup("dataset must be an object");
        return NULL;
    }
    json_value *units = json_obj_get(dataset, "units");
    json_value *questions = json_obj_get(dataset, "questions");
    if (!units || units->type != JSON_ARRAY) {
        *err = wu_strdup("dataset must contain a units array");
        return NULL;
    }
    if (!questions || questions->type != JSON_ARRAY) {
        *err = wu_strdup("dataset must contain a questions array");
        return NULL;
    }
    json_value *norm_units = json_new_array();
    for (size_t i = 0; i < units->u.array.len; i++) {
        json_value *u = units->u.array.items[i];
        if (u->type != JSON_OBJECT) {
            *err = wu_strdup("dataset unit must be an object");
            json_free(norm_units);
            return NULL;
        }
        json_value *id = json_obj_get(u, "id");
        if (!id || id->type != JSON_STRING) {
            *err = wu_strdup("dataset unit missing string id");
            json_free(norm_units);
            return NULL;
        }
        json_value *nu = json_clone(u);
        if (!json_obj_has(nu, "date")) {
            json_obj_set(nu, "date", json_new_string(""));
        }
        json_value *messages = json_obj_get(nu, "messages");
        if (!messages || messages->type != JSON_ARRAY) {
            json_value *wrapped = json_new_array();
            const char *content = json_obj_get_str(nu, "content", "");
            json_value *m = json_new_object();
            json_obj_set(m, "role", json_new_string("user"));
            json_obj_set(m, "content", json_new_string(content));
            json_array_push(wrapped, m);
            json_obj_set(nu, "messages", wrapped);
        }
        json_value *msgs = json_obj_get(nu, "messages");
        for (size_t m = 0; m < msgs->u.array.len; m++) {
            json_value *msg = msgs->u.array.items[m];
            if (msg->type != JSON_OBJECT || !json_obj_get(msg, "content") ||
                json_obj_get(msg, "content")->type != JSON_STRING) {
                *err = wu_strdup("dataset message must have string content");
                json_free(nu);
                json_free(norm_units);
                return NULL;
            }
        }
        json_array_push(norm_units, nu);
    }
    json_value *norm_questions = json_new_array();
    for (size_t i = 0; i < questions->u.array.len; i++) {
        json_value *q = questions->u.array.items[i];
        if (q->type != JSON_OBJECT) {
            *err = wu_strdup("dataset question must be an object");
            json_free(norm_units);
            json_free(norm_questions);
            return NULL;
        }
        json_value *id = json_obj_get(q, "id");
        json_value *question = json_obj_get(q, "question");
        if (!id || id->type != JSON_STRING || !question || question->type != JSON_STRING) {
            *err = wu_strdup("dataset question requires string id and question");
            json_free(norm_units);
            json_free(norm_questions);
            return NULL;
        }
        json_array_push(norm_questions, json_clone(q));
    }
    json_value *plan = json_new_object();
    json_obj_set(plan, "units", norm_units);
    json_obj_set(plan, "questions", norm_questions);
    json_obj_set(plan, "settingsHash", json_new_string(settings_hash ? settings_hash : ""));
    char now[32];
    date_now_iso8601(now);
    json_obj_set(plan, "frozenAt", json_new_string(now));
    char *hash = provider_plan_hash(plan);
    json_obj_set(plan, "planHash", json_new_string(hash ? hash : ""));
    free(hash);
    return plan;
}

static const char *state_find(const json_value *state, const char *unit_id)
{
    json_value *units = json_obj_get(state, "units");
    if (!units || units->type != JSON_ARRAY) {
        return NULL;
    }
    for (size_t i = 0; i < units->u.array.len; i++) {
        json_value *u = units->u.array.items[i];
        if (json_is_string(json_obj_get(u, "unitId"), unit_id)) {
            return json_obj_get_str(u, "documentId", NULL);
        }
    }
    return NULL;
}

static void state_set(json_value *state, const char *unit_id, const char *doc_id)
{
    json_value *units = json_obj_get(state, "units");
    if (!units || units->type != JSON_ARRAY) {
        units = json_new_array();
        json_obj_set(state, "units", units);
    }
    for (size_t i = 0; i < units->u.array.len; i++) {
        json_value *u = units->u.array.items[i];
        if (json_is_string(json_obj_get(u, "unitId"), unit_id)) {
            json_obj_set(u, "documentId", json_new_string(doc_id));
            return;
        }
    }
    json_value *u = json_new_object();
    json_obj_set(u, "unitId", json_new_string(unit_id));
    json_obj_set(u, "documentId", json_new_string(doc_id));
    json_array_push(units, u);
}

static json_value *load_or_create_state(const char *run_dir, char **err)
{
    char path[1200];
    set_path(run_dir, "ingest_state.json", path, sizeof(path));
    if (file_exists(path)) {
        json_value *st = provider_read_json(path, err);
        if (!st) {
            return NULL;
        }
        if (st->type != JSON_OBJECT) {
            json_free(st);
            *err = wu_strdup("ingest_state.json must be an object");
            return NULL;
        }
        if (!json_obj_get(st, "units")) {
            json_obj_set(st, "units", json_new_array());
        }
        return st;
    }
    json_value *st = json_new_object();
    json_obj_set(st, "units", json_new_array());
    return st;
}

static const json_value *find_unit(const json_value *plan, const char *unit_id)
{
    json_value *units = json_obj_get(plan, "units");
    if (!units || units->type != JSON_ARRAY || !unit_id) {
        return NULL;
    }
    for (size_t i = 0; i < units->u.array.len; i++) {
        json_value *u = units->u.array.items[i];
        if (json_is_string(json_obj_get(u, "id"), unit_id)) {
            return u;
        }
    }
    return NULL;
}

static const json_value *find_answer(const json_value *answers, const char *question_id)
{
    json_value *arr = json_obj_get(answers, "answers");
    if (!arr || arr->type != JSON_ARRAY) {
        return NULL;
    }
    for (size_t i = 0; i < arr->u.array.len; i++) {
        json_value *a = arr->u.array.items[i];
        if (json_is_string(json_obj_get(a, "questionId"), question_id)) {
            return a;
        }
    }
    return NULL;
}

static int poll_document(provider_ctx_t *ctx, const char *ns, const char *doc_id,
                         int max_attempts, char **err)
{
    char path[512];
    snprintf(path, sizeof(path), "/ns/%s/document/%s", ns, doc_id);
    for (int attempt = 1; attempt <= max_attempts; attempt++) {
        transport_response_t resp;
        int used = 0;
        char *serr = NULL;
        int rc = provider_send(ctx, "poll", "GET", path, NULL, NULL, 0, NULL, 0,
                               &resp, &used, &serr);
        if (rc != 0) {
            *err = serr ? serr : wu_strdup("poll request failed");
            return -1;
        }
        if (resp.status == 404) {
            transport_response_free(&resp);
            return 1;
        }
        if (resp.status < 200 || resp.status >= 300) {
            char msg[256];
            snprintf(msg, sizeof(msg), "poll failed with HTTP %d", resp.status);
            *err = wu_strdup(msg);
            transport_response_free(&resp);
            return -1;
        }
        char *perr = NULL;
        json_value *doc = json_parse(resp.body ? resp.body : "", resp.body_len, &perr);
        transport_response_free(&resp);
        if (!doc || doc->type != JSON_OBJECT) {
            free(perr);
            json_free(doc);
            *err = wu_strdup("malformed document readiness response");
            return -1;
        }
        const char *status = json_obj_get_str(doc, "status", "");
        const char *dreaming = json_obj_get_str(doc, "dreamingStatus", "");
        int ready = strcmp(status, "done") == 0 && strcmp(dreaming, "done") == 0;
        int failed = strcmp(status, "failed") == 0;
        json_free(doc);
        if (ready) {
            return 0;
        }
        if (failed) {
            *err = wu_strdup("document entered failed status");
            return -1;
        }
    }
    *err = wu_strdup("document did not reach done/dreamingStatus done");
    return -1;
}

static int ingest_one(provider_ctx_t *ctx, const char *ns, const json_value *plan,
                      const json_value *unit, json_value *state, int frozen, char **err)
{
    const char *unit_id = json_obj_get_str(unit, "id", "");
    const char *known_doc = state_find(state, unit_id);
    char doc_id[64];
    if (known_doc && known_doc[0]) {
        snprintf(doc_id, sizeof(doc_id), "%s", known_doc);
        int prc = poll_document(ctx, ns, doc_id, 2, err);
        if (prc == 0) {
            return 0;
        }
        if (prc < 0) {
            return -1;
        }
        if (frozen) {
            *err = wu_strdup("frozen run cannot re-ingest a missing document");
            return -1;
        }
    }
    if (frozen) {
        *err = wu_strdup("write attempted after freeze barrier");
        return -1;
    }
    char *built = provider_build_doc_id(unit);
    snprintf(doc_id, sizeof(doc_id), "%s", built ? built : "doc");
    free(built);
    char *content = provider_build_content(unit);
    json_value *payload = json_new_object();
    json_obj_set(payload, "content", json_new_string(content));
    json_obj_set(payload, "id", json_new_string(doc_id));
    json_obj_set(payload, "taskType", json_new_string("memory"));
    json_obj_set(payload, "dreaming", json_new_string("dynamic"));
    const char *date = json_obj_get_str(unit, "date", "");
    if (date && date[0]) {
        json_obj_set(payload, "date", json_new_string(date));
    }
    free(content);
    char *aerr = NULL;
    if (provider_audit_ingest(payload, json_obj_get(plan, "questions"), &aerr) != 0) {
        *err = aerr;
        json_free(payload);
        return -1;
    }
    char *verr = NULL;
    if (validate_document_create(payload, &verr) != 0) {
        *err = verr;
        json_free(payload);
        return -1;
    }
    size_t blen = 0;
    char *body = json_to_string(payload, &blen);
    json_free(payload);
    if (!body) {
        *err = wu_strdup("unable to serialize ingest payload");
        return -1;
    }
    char path[512];
    snprintf(path, sizeof(path), "/ns/%s/document", ns);
    const char *hn[] = {"Content-Type"};
    const char *hv[] = {"application/json"};
    transport_response_t resp;
    int used = 0;
    int rc = provider_send(ctx, "ingest", "POST", path, hn, hv, 1, body, blen,
                           &resp, &used, &err);
    free(body);
    if (rc != 0) {
        if (!*err) *err = wu_strdup("ingest request failed");
        return -1;
    }
    if (resp.status < 200 || resp.status >= 300) {
        char msg[256];
        snprintf(msg, sizeof(msg), "ingest failed with HTTP %d", resp.status);
        *err = wu_strdup(msg);
        transport_response_free(&resp);
        return -1;
    }
    char *perr = NULL;
    json_value *parsed = json_parse(resp.body ? resp.body : "", resp.body_len, &perr);
    transport_response_free(&resp);
    if (!parsed || parsed->type != JSON_OBJECT) {
        free(perr);
        json_free(parsed);
        *err = wu_strdup("malformed ingest response");
        return -1;
    }
    const char *returned_id = json_obj_get_str(parsed, "id", NULL);
    if (!returned_id || !returned_id[0]) {
        json_free(parsed);
        *err = wu_strdup("ingest response missing id");
        return -1;
    }
    snprintf(doc_id, sizeof(doc_id), "%s", returned_id);
    json_free(parsed);

    int prc = poll_document(ctx, ns, doc_id, ctx->max_attempts > 0 ? 50 : 50, err);
    if (prc != 0) {
        if (*err == NULL) *err = wu_strdup("document readiness polling failed");
        return -1;
    }
    state_set(state, unit_id, doc_id);
    json_value *ready = json_new_object();
    json_obj_set(ready, "unitId", json_new_string(unit_id));
    json_obj_set(ready, "documentId", json_new_string(doc_id));
    json_obj_set(ready, "status", json_new_string("done"));
    json_obj_set(ready, "dreamingStatus", json_new_string("done"));
    ledger_append(ctx->ledger, "document_ready", ready, NULL, NULL);
    json_free(ready);
    return 0;
}

static void record_deviation(json_value *deviations, const char *name, const char *reason,
                             const char *first_question)
{
    for (size_t i = 0; i < deviations->u.array.len; i++) {
        if (json_is_string(json_obj_get(deviations->u.array.items[i], "name"), name)) {
            return;
        }
    }
    json_value *d = json_new_object();
    json_obj_set(d, "type", json_new_string("request-header"));
    json_obj_set(d, "name", json_new_string(name));
    json_obj_set(d, "reason", json_new_string(reason));
    json_obj_set(d, "firstQuestionId", json_new_string(first_question ? first_question : ""));
    json_array_push(deviations, d);
}

static int answer_one(provider_ctx_t *ctx, const char *ns, const json_value *settings,
                      const json_value *plan, const json_value *question,
                      json_value *deviations, int *search_limit,
                      json_value **out_entry, char **err)
{
    const char *qid = json_obj_get_str(question, "id", "");
    const char *qtext = json_obj_get_str(question, "question", "");
    const char *mode = json_obj_get_str(settings, "searchMode", "hybrid");
    json_value *body = json_new_object();
    json_obj_set(body, "query", json_new_string(qtext));
    json_obj_set(body, "searchMode", json_new_string(mode));
    json_obj_set(body, "limit", json_new_number((double)(*search_limit > 0 ? *search_limit : 10)));
    json_value *include = json_new_object();
    json_obj_set(include, "chunks", json_new_bool(1));
    json_obj_set(include, "memories", json_new_bool(1));
    json_obj_set(body, "include", include);
    char *verr = NULL;
    if (validate_search_request(body, &verr) != 0) {
        *err = verr;
        json_free(body);
        return -1;
    }

    const char *ref = json_obj_get_str(question, "referenceDate", NULL);
    if (!ref || !*ref) {
        ref = json_obj_get_str(question, "date", NULL);
    }
    const char *unit_id = json_obj_get_str(question, "unitId", NULL);
    if ((!ref || !*ref) && unit_id) {
        const json_value *unit = find_unit(plan, unit_id);
        if (unit) {
            ref = json_obj_get_str(unit, "date", NULL);
        }
    }
    if (ref && *ref && !date_is_iso8601(ref)) {
        *err = wu_strdup("invalid reference date on question");
        json_free(body);
        return -1;
    }
    const char *hn[1];
    const char *hv[1];
    int hc = 0;
    if (ref && *ref) {
        hn[0] = "x-supermemory-reference-date";
        hv[0] = ref;
        hc = 1;
        record_deviation(deviations, "x-supermemory-reference-date",
                         "MemoryBench requires resolving relative dates against the historical conversation date",
                         qid);
    }
    size_t blen = 0;
    char *payload = json_to_string(body, &blen);
    json_free(body);
    if (!payload) {
        *err = wu_strdup("unable to serialize search payload");
        return -1;
    }
    char path[512];
    snprintf(path, sizeof(path), "/ns/%s/search", ns);
    transport_response_t resp;
    int used = 0;
    int rc = provider_send(ctx, "search", "POST", path, hn, hv, hc, payload, blen,
                           &resp, &used, &err);
    free(payload);
    if (rc != 0) {
        if (!*err) *err = wu_strdup("search request failed");
        return -1;
    }
    if (resp.status < 200 || resp.status >= 300) {
        char msg[256];
        snprintf(msg, sizeof(msg), "search failed with HTTP %d", resp.status);
        *err = wu_strdup(msg);
        transport_response_free(&resp);
        return -1;
    }
    char *perr = NULL;
    json_value *parsed = json_parse(resp.body ? resp.body : "", resp.body_len, &perr);
    transport_response_free(&resp);
    if (!parsed || parsed->type != JSON_OBJECT) {
        free(perr);
        json_free(parsed);
        *err = wu_strdup("malformed search response");
        return -1;
    }
    json_value *results = json_obj_get(parsed, "results");
    if (!results || results->type != JSON_ARRAY || !json_obj_has(parsed, "searchTime")) {
        json_free(parsed);
        *err = wu_strdup("search response missing required fields");
        return -1;
    }
    int no_results = results->u.array.len == 0;
    char answer_buf[512];
    answer_buf[0] = '\0';
    json_value *context_ids = json_new_array();
    if (!no_results) {
        const char *top = json_obj_get_str(results->u.array.items[0], "content", "");
        wu_utf8_truncate(top, 280, answer_buf, sizeof(answer_buf));
        wu_trim(answer_buf);
        for (size_t i = 0; i < results->u.array.len && i < 10; i++) {
            const char *rid = json_obj_get_str(results->u.array.items[i], "id", NULL);
            if (rid) {
                json_array_push(context_ids, json_new_string(rid));
            }
        }
    }
    json_value *entry = json_new_object();
    json_obj_set(entry, "questionId", json_new_string(qid));
    json_obj_set(entry, "question", json_new_string(qtext));
    json_obj_set(entry, "answer", json_new_string(answer_buf));
    json_obj_set(entry, "noResults", json_new_bool(no_results));
    json_obj_set(entry, "contextIds", context_ids);
    json_obj_set(entry, "referenceDate", ref && *ref ? json_new_string(ref) : json_new_null());
    json_obj_set(entry, "referenceDateUsed", json_new_bool(hc > 0));
    json_obj_set(entry, "readerPromptId", json_new_string(READER_PROMPT_ID));
    json_obj_set(entry, "readerPrompt", json_new_string(READER_PROMPT));
    json_obj_set(entry, "attempts", json_new_number((double)used));
    json_value *stime = json_obj_get(parsed, "searchTime");
    if (stime && stime->type == JSON_NUMBER) {
        json_obj_set(entry, "searchTime", json_new_number(stime->u.number));
    } else {
        json_obj_set(entry, "searchTime", json_new_number(0));
    }
    json_free(parsed);
    *out_entry = entry;
    *err = NULL;
    return 0;
}
