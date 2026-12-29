#include "ledger.h"
#include "date.h"
#include "fileutil.h"
#include "sha256.h"
#include "strutil.h"
#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define GENESIS_HASH "0000000000000000000000000000000000000000000000000000000000000000"

struct ledger {
    char *path;
    FILE *fp;
    char last_hash[65];
    long long last_seq;
};

static int key_is_sensitive(const char *key)
{
    char lower[128];
    size_t n = strlen(key);
    if (n >= sizeof(lower)) {
        n = sizeof(lower) - 1;
    }
    for (size_t i = 0; i < n; i++) {
        lower[i] = (char)tolower((unsigned char)key[i]);
    }
    lower[n] = '\0';
    static const char *const sensitive[] = {
        "authorization", "api_key", "apikey", "api-key", "password", "secret",
        "cookie", "credential", "access_token", "refresh_token", "x-api-key",
        "client_secret"
    };
    for (size_t i = 0; i < sizeof(sensitive) / sizeof(sensitive[0]); i++) {
        if (strstr(lower, sensitive[i])) {
            return 1;
        }
    }
    if (strcmp(lower, "token") == 0) {
        return 1;
    }
    size_t len = strlen(lower);
    if (len >= 6 && (strcmp(lower + len - 6, "_token") == 0 || strcmp(lower + len - 6, "-token") == 0)) {
        return 1;
    }
    return 0;
}

char *ledger_redact_string(const char *s)
{
    if (!s) {
        return wu_strdup("");
    }
    buf_t out;
    buf_init(&out);
    const char *p = s;
    while (*p) {
        if (strncmp(p, "Bearer ", 7) == 0) {
            buf_append_str(&out, "Bearer [REDACTED]");
            p += 7;
            while (*p && !isspace((unsigned char)*p) && *p != '"' && *p != ',' && *p != '}') {
                p++;
            }
            continue;
        }
        if ((strncmp(p, "sk-", 3) == 0 || strncmp(p, "ghp_", 4) == 0 || strncmp(p, "xoxb-", 5) == 0) &&
            (p == s || !isalnum((unsigned char)p[-1]))) {
            buf_append_str(&out, "[REDACTED]");
            if (strncmp(p, "sk-", 3) == 0) p += 3;
            else if (strncmp(p, "ghp_", 4) == 0) p += 4;
            else p += 5;
            while (*p && (isalnum((unsigned char)*p) || *p == '_' || *p == '-')) {
                p++;
            }
            continue;
        }
        buf_append_char(&out, *p);
        p++;
    }
    return buf_detach(&out, NULL);
}

json_value *ledger_redact_json(const json_value *v)
{
    if (!v) {
        return json_new_null();
    }
    switch (v->type) {
    case JSON_OBJECT: {
        json_value *out = json_new_object();
        for (size_t i = 0; i < v->u.object.len; i++) {
            const char *key = v->u.object.members[i].key;
            json_value *val = v->u.object.members[i].value;
            if (key_is_sensitive(key)) {
                json_obj_set(out, key, json_new_string("[REDACTED]"));
            } else {
                json_obj_set(out, key, ledger_redact_json(val));
            }
        }
        return out;
    }
    case JSON_ARRAY: {
        json_value *out = json_new_array();
        for (size_t i = 0; i < v->u.array.len; i++) {
            json_array_push(out, ledger_redact_json(v->u.array.items[i]));
        }
        return out;
    }
    case JSON_STRING: {
        char *safe = ledger_redact_string(v->u.string.value);
        json_value *out = json_new_string(safe ? safe : "");
        free(safe);
        return out;
    }
    default:
        return json_clone(v);
    }
}

static void entry_hash(json_value *entry, char out[65])
{
    json_value *copy = json_clone(entry);
    json_obj_set(copy, "hash", json_new_null());
    buf_t buf;
    buf_init(&buf);
    json_write_canonical(&buf, copy);
    sha256_hex(buf.data ? buf.data : "", buf.len, out);
    buf_free(&buf);
    json_free(copy);
}

static int scan_ledger(const char *path, char last_hash[65], long long *last_seq,
                       int verify, char **err)
{
    snprintf(last_hash, 65, "%s", GENESIS_HASH);
    if (last_seq) {
        *last_seq = 0;
    }
    FILE *f = fopen(path, "rb");
    if (!f) {
        if (verify) {
            if (err) *err = wu_strdup("cannot open ledger");
            return -1;
        }
        return 0;
    }
    char *line = NULL;
    size_t cap = 0;
    ssize_t n;
    long long seq = 0;
    char prev[65];
    snprintf(prev, sizeof(prev), "%s", GENESIS_HASH);
    while ((n = getline(&line, &cap, f)) >= 0) {
        while (n > 0 && (line[n - 1] == '\n' || line[n - 1] == '\r')) {
            line[--n] = '\0';
        }
        if (n == 0) {
            continue;
        }
        char *perr = NULL;
        json_value *entry = json_parse(line, (size_t)n, &perr);
        if (!entry) {
            if (verify && err) {
                char msg[256];
                snprintf(msg, sizeof(msg), "ledger line %lld invalid JSON: %s", seq + 1, perr ? perr : "parse error");
                *err = wu_strdup(msg);
            }
            free(perr);
            free(line);
            fclose(f);
            return -1;
        }
        json_value *seqv = json_obj_get(entry, "seq");
        const char *hash = json_obj_get_str(entry, "hash", NULL);
        const char *prev_field = json_obj_get_str(entry, "prev", NULL);
        int ok = seqv && seqv->type == JSON_NUMBER && hash && prev_field &&
                 (long long)seqv->u.number == seq + 1;
        if (verify) {
            char want[65];
            entry_hash(entry, want);
            if (!ok || strcmp(hash, want) != 0 || strcmp(prev_field, prev) != 0) {
                if (err) {
                    char msg[256];
                    snprintf(msg, sizeof(msg), "ledger chain mismatch at seq %lld", seq + 1);
                    *err = wu_strdup(msg);
                }
                json_free(entry);
                free(line);
                fclose(f);
                return -1;
            }
        }
        seq++;
        if (hash) {
            snprintf(prev, sizeof(prev), "%s", hash);
        }
        json_free(entry);
    }
    free(line);
    fclose(f);
    snprintf(last_hash, 65, "%s", prev);
    if (last_seq) {
        *last_seq = seq;
    }
    return 0;
}

int ledger_verify_file(const char *path, char **err)
{
    char hash[65];
    return scan_ledger(path, hash, NULL, 1, err);
}

ledger_t *ledger_open(const char *path, char **err)
{
    ledger_t *l = calloc(1, sizeof(*l));
    if (!l) {
        if (err) *err = wu_strdup("out of memory");
        return NULL;
    }
    l->path = wu_strdup(path);
    char last[65];
    long long seq = 0;
    if (scan_ledger(path, last, &seq, 1, err) != 0) {
        free(l->path);
        free(l);
        return NULL;
    }
    snprintf(l->last_hash, sizeof(l->last_hash), "%s", last);
    l->last_seq = seq;
    l->fp = fopen(path, "a");
    if (!l->fp) {
        if (err) *err = wu_strdup("cannot open ledger for append");
        free(l->path);
        free(l);
        return NULL;
    }
    return l;
}

void ledger_close(ledger_t *l)
{
    if (!l) {
        return;
    }
    if (l->fp) {
        fflush(l->fp);
        fclose(l->fp);
    }
    free(l->path);
    free(l);
}

const char *ledger_last_hash(const ledger_t *l)
{
    return l ? l->last_hash : GENESIS_HASH;
}

long long ledger_last_seq(const ledger_t *l)
{
    return l ? l->last_seq : 0;
}

int ledger_append(ledger_t *l, const char *event, const json_value *data,
                  json_value **entry_out, char **err)
{
    if (!l || !l->fp) {
        if (err) *err = wu_strdup("ledger not open");
        return -1;
    }
    char ts[32];
    date_now_iso8601(ts);
    json_value *entry = json_new_object();
    json_obj_set(entry, "seq", json_new_number((double)(l->last_seq + 1)));
    json_obj_set(entry, "ts", json_new_string(ts));
    json_obj_set(entry, "event", json_new_string(event ? event : ""));
    json_obj_set(entry, "data", ledger_redact_json(data ? data : json_new_object()));
    json_obj_set(entry, "prev", json_new_string(l->last_hash));
    char hash[65];
    entry_hash(entry, hash);
    json_obj_set(entry, "hash", json_new_string(hash));
    buf_t line;
    buf_init(&line);
    json_write(&line, entry);
    buf_append_char(&line, '\n');
    size_t wrote = fwrite(line.data, 1, line.len, l->fp);
    fflush(l->fp);
    int ok = wrote == line.len;
    buf_free(&line);
    if (!ok) {
        json_free(entry);
        if (err) *err = wu_strdup("ledger write failed");
        return -1;
    }
    l->last_seq++;
    snprintf(l->last_hash, sizeof(l->last_hash), "%s", hash);
    if (entry_out) {
        *entry_out = entry;
    } else {
        json_free(entry);
    }
    return 0;
}
