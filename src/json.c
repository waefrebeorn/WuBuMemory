#include "json.h"
#include <ctype.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    const char *s;
    size_t len;
    size_t pos;
    int depth;
    char *error;
} jparser;

static void jp_error(jparser *p, const char *fmt, ...)
{
    if (p->error) {
        return;
    }
    char msg[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof(msg), fmt, ap);
    va_end(ap);
    size_t n = strlen(msg);
    p->error = malloc(n + 1);
    if (p->error) {
        memcpy(p->error, msg, n + 1);
    }
}

static void jp_skip_ws(jparser *p)
{
    while (p->pos < p->len) {
        char c = p->s[p->pos];
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
            p->pos++;
        } else {
            break;
        }
    }
}

static int parse_hex4(jparser *p, unsigned *out)
{
    if (p->pos + 4 > p->len) {
        jp_error(p, "truncated unicode escape");
        return -1;
    }
    unsigned v = 0;
    for (int i = 0; i < 4; i++) {
        char c = p->s[p->pos++];
        unsigned d;
        if (c >= '0' && c <= '9') {
            d = (unsigned)(c - '0');
        } else if (c >= 'a' && c <= 'f') {
            d = (unsigned)(c - 'a') + 10u;
        } else if (c >= 'A' && c <= 'F') {
            d = (unsigned)(c - 'A') + 10u;
        } else {
            jp_error(p, "invalid unicode escape");
            return -1;
        }
        v = (v << 4) | d;
    }
    *out = v;
    return 0;
}

static void utf8_encode(buf_t *b, unsigned cp)
{
    if (cp <= 0x7f) {
        buf_append_char(b, (char)cp);
    } else if (cp <= 0x7ff) {
        buf_append_char(b, (char)(0xc0u | (cp >> 6)));
        buf_append_char(b, (char)(0x80u | (cp & 0x3fu)));
    } else if (cp <= 0xffff) {
        buf_append_char(b, (char)(0xe0u | (cp >> 12)));
        buf_append_char(b, (char)(0x80u | ((cp >> 6) & 0x3fu)));
        buf_append_char(b, (char)(0x80u | (cp & 0x3fu)));
    } else {
        buf_append_char(b, (char)(0xf0u | (cp >> 18)));
        buf_append_char(b, (char)(0x80u | ((cp >> 12) & 0x3fu)));
        buf_append_char(b, (char)(0x80u | ((cp >> 6) & 0x3fu)));
        buf_append_char(b, (char)(0x80u | (cp & 0x3fu)));
    }
}

static json_value *parse_string_value(jparser *p)
{
    if (p->pos >= p->len || p->s[p->pos] != '"') {
        jp_error(p, "expected string");
        return NULL;
    }
    p->pos++;
    buf_t out;
    buf_init(&out);
    while (p->pos < p->len) {
        unsigned char c = (unsigned char)p->s[p->pos++];
        if (c == '"') {
            json_value *v = json_new_string_len(out.data ? out.data : "", out.len);
            buf_free(&out);
            return v;
        }
        if (c < 0x20) {
            jp_error(p, "control character in string");
            buf_free(&out);
            return NULL;
        }
        if (c != '\\') {
            buf_append_char(&out, (char)c);
            continue;
        }
        if (p->pos >= p->len) {
            jp_error(p, "unterminated escape");
            buf_free(&out);
            return NULL;
        }
        char esc = p->s[p->pos++];
        switch (esc) {
        case '"': buf_append_char(&out, '"'); break;
        case '\\': buf_append_char(&out, '\\'); break;
        case '/': buf_append_char(&out, '/'); break;
        case 'b': buf_append_char(&out, '\b'); break;
        case 'f': buf_append_char(&out, '\f'); break;
        case 'n': buf_append_char(&out, '\n'); break;
        case 'r': buf_append_char(&out, '\r'); break;
        case 't': buf_append_char(&out, '\t'); break;
        case 'u': {
            unsigned cp = 0;
            if (parse_hex4(p, &cp) != 0) {
                buf_free(&out);
                return NULL;
            }
            if (cp >= 0xd800u && cp <= 0xdbffu) {
                if (p->pos + 2 > p->len || p->s[p->pos] != '\\' || p->s[p->pos + 1] != 'u') {
                    jp_error(p, "missing low surrogate");
                    buf_free(&out);
                    return NULL;
                }
                p->pos += 2;
                unsigned lo = 0;
                if (parse_hex4(p, &lo) != 0 || lo < 0xdc00u || lo > 0xdfffu) {
                    jp_error(p, "invalid low surrogate");
                    buf_free(&out);
                    return NULL;
                }
                cp = 0x10000u + ((cp - 0xd800u) << 10) + (lo - 0xdc00u);
            } else if (cp >= 0xdc00u && cp <= 0xdfffu) {
                jp_error(p, "unexpected low surrogate");
                buf_free(&out);
                return NULL;
            }
            utf8_encode(&out, cp);
            break;
        }
        default:
            jp_error(p, "invalid escape");
            buf_free(&out);
            return NULL;
        }
    }
    jp_error(p, "unterminated string");
    buf_free(&out);
    return NULL;
}

static json_value *parse_value(jparser *p);

static json_value *parse_array(jparser *p)
{
    p->pos++;
    json_value *arr = json_new_array();
    if (!arr) {
        jp_error(p, "out of memory");
        return NULL;
    }
    jp_skip_ws(p);
    if (p->pos < p->len && p->s[p->pos] == ']') {
        p->pos++;
        return arr;
    }
    for (;;) {
        json_value *item = parse_value(p);
        if (!item) {
            json_free(arr);
            return NULL;
        }
        json_array_push(arr, item);
        jp_skip_ws(p);
        if (p->pos >= p->len) {
            jp_error(p, "unterminated array");
            json_free(arr);
            return NULL;
        }
        char c = p->s[p->pos++];
        if (c == ']') {
            return arr;
        }
        if (c != ',') {
            jp_error(p, "expected ',' or ']'");
            json_free(arr);
            return NULL;
        }
        jp_skip_ws(p);
    }
}

static json_value *parse_object(jparser *p)
{
    p->pos++;
    json_value *obj = json_new_object();
    if (!obj) {
        jp_error(p, "out of memory");
        return NULL;
    }
    jp_skip_ws(p);
    if (p->pos < p->len && p->s[p->pos] == '}') {
        p->pos++;
        return obj;
    }
    for (;;) {
        jp_skip_ws(p);
        json_value *key = parse_string_value(p);
        if (!key) {
            json_free(obj);
            return NULL;
        }
        jp_skip_ws(p);
        if (p->pos >= p->len || p->s[p->pos] != ':') {
            jp_error(p, "expected ':'");
            json_free(key);
            json_free(obj);
            return NULL;
        }
        p->pos++;
        jp_skip_ws(p);
        json_value *val = parse_value(p);
        if (!val) {
            json_free(key);
            json_free(obj);
            return NULL;
        }
        if (json_obj_has(obj, key->u.string.value)) {
            jp_error(p, "duplicate object key");
            json_free(key);
            json_free(val);
            json_free(obj);
            return NULL;
        }
        json_obj_set(obj, key->u.string.value, val);
        json_free(key);
        jp_skip_ws(p);
        if (p->pos >= p->len) {
            jp_error(p, "unterminated object");
            json_free(obj);
            return NULL;
        }
        char c = p->s[p->pos++];
        if (c == '}') {
            return obj;
        }
        if (c != ',') {
            jp_error(p, "expected ',' or '}'");
            json_free(obj);
            return NULL;
        }
    }
}

static json_value *parse_number(jparser *p)
{
    size_t start = p->pos;
    if (p->pos < p->len && p->s[p->pos] == '-') {
        p->pos++;
    }
    if (p->pos >= p->len) {
        jp_error(p, "invalid number");
        return NULL;
    }
    if (p->s[p->pos] == '0') {
        p->pos++;
    } else if (p->s[p->pos] >= '1' && p->s[p->pos] <= '9') {
        while (p->pos < p->len && isdigit((unsigned char)p->s[p->pos])) {
            p->pos++;
        }
    } else {
        jp_error(p, "invalid number");
        return NULL;
    }
    if (p->pos < p->len && p->s[p->pos] == '.') {
        p->pos++;
        if (p->pos >= p->len || !isdigit((unsigned char)p->s[p->pos])) {
            jp_error(p, "invalid fraction");
            return NULL;
        }
        while (p->pos < p->len && isdigit((unsigned char)p->s[p->pos])) {
            p->pos++;
        }
    }
    if (p->pos < p->len && (p->s[p->pos] == 'e' || p->s[p->pos] == 'E')) {
        p->pos++;
        if (p->pos < p->len && (p->s[p->pos] == '+' || p->s[p->pos] == '-')) {
            p->pos++;
        }
        if (p->pos >= p->len || !isdigit((unsigned char)p->s[p->pos])) {
            jp_error(p, "invalid exponent");
            return NULL;
        }
        while (p->pos < p->len && isdigit((unsigned char)p->s[p->pos])) {
            p->pos++;
        }
    }
    size_t n = p->pos - start;
    char tmp[512];
    if (n >= sizeof(tmp)) {
        jp_error(p, "number too long");
        return NULL;
    }
    memcpy(tmp, p->s + start, n);
    tmp[n] = '\0';
    char *end = NULL;
    double val = strtod(tmp, &end);
    if (!end || *end != '\0' || !isfinite(val)) {
        jp_error(p, "invalid number value");
        return NULL;
    }
    return json_new_number(val);
}

static json_value *parse_value(jparser *p)
{
    jp_skip_ws(p);
    if (p->pos >= p->len) {
        jp_error(p, "unexpected end of input");
        return NULL;
    }
    if (++p->depth > 128) {
        jp_error(p, "nesting too deep");
        return NULL;
    }
    char c = p->s[p->pos];
    json_value *v = NULL;
    if (c == '{') {
        v = parse_object(p);
    } else if (c == '[') {
        v = parse_array(p);
    } else if (c == '"') {
        v = parse_string_value(p);
    } else if (c == 't') {
        if (p->pos + 4 <= p->len && memcmp(p->s + p->pos, "true", 4) == 0) {
            p->pos += 4;
            v = json_new_bool(1);
        } else {
            jp_error(p, "invalid literal");
        }
    } else if (c == 'f') {
        if (p->pos + 5 <= p->len && memcmp(p->s + p->pos, "false", 5) == 0) {
            p->pos += 5;
            v = json_new_bool(0);
        } else {
            jp_error(p, "invalid literal");
        }
    } else if (c == 'n') {
        if (p->pos + 4 <= p->len && memcmp(p->s + p->pos, "null", 4) == 0) {
            p->pos += 4;
            v = json_new_null();
        } else {
            jp_error(p, "invalid literal");
        }
    } else if (c == '-' || isdigit((unsigned char)c)) {
        v = parse_number(p);
    } else {
        jp_error(p, "unexpected character");
    }
    p->depth--;
    return v;
}

json_value *json_parse(const char *text, size_t len, char **error)
{
    if (error) {
        *error = NULL;
    }
    if (!text) {
        if (error) {
            *error = strdup("null input");
        }
        return NULL;
    }
    jparser p = {text, len, 0, 0, NULL};
    json_value *v = parse_value(&p);
    if (v) {
        jp_skip_ws(&p);
        if (p.pos != p.len) {
            jp_error(&p, "trailing data");
            json_free(v);
            v = NULL;
        }
    }
    if (!v && error) {
        *error = p.error ? p.error : strdup("parse error");
        p.error = NULL;
    }
    free(p.error);
    return v;
}

json_value *json_new_null(void)
{
    json_value *v = calloc(1, sizeof(*v));
    if (v) {
        v->type = JSON_NULL;
    }
    return v;
}

json_value *json_new_bool(int b)
{
    json_value *v = calloc(1, sizeof(*v));
    if (v) {
        v->type = JSON_BOOL;
        v->u.boolean = b ? 1 : 0;
    }
    return v;
}

json_value *json_new_number(double n)
{
    json_value *v = calloc(1, sizeof(*v));
    if (v) {
        v->type = JSON_NUMBER;
        v->u.number = n;
    }
    return v;
}

json_value *json_new_string_len(const char *s, size_t len)
{
    json_value *v = calloc(1, sizeof(*v));
    if (!v) {
        return NULL;
    }
    v->type = JSON_STRING;
    v->u.string.value = malloc(len + 1);
    if (!v->u.string.value) {
        free(v);
        return NULL;
    }
    if (len > 0) {
        memcpy(v->u.string.value, s, len);
    }
    v->u.string.value[len] = '\0';
    v->u.string.len = len;
    return v;
}

json_value *json_new_string(const char *s)
{
    if (!s) {
        s = "";
    }
    return json_new_string_len(s, strlen(s));
}

json_value *json_new_array(void)
{
    json_value *v = calloc(1, sizeof(*v));
    if (v) {
        v->type = JSON_ARRAY;
    }
    return v;
}

json_value *json_new_object(void)
{
    json_value *v = calloc(1, sizeof(*v));
    if (v) {
        v->type = JSON_OBJECT;
    }
    return v;
}

void json_free(json_value *v)
{
    if (!v) {
        return;
    }
    switch (v->type) {
    case JSON_STRING:
        free(v->u.string.value);
        break;
    case JSON_ARRAY:
        for (size_t i = 0; i < v->u.array.len; i++) {
            json_free(v->u.array.items[i]);
        }
        free(v->u.array.items);
        break;
    case JSON_OBJECT:
        for (size_t i = 0; i < v->u.object.len; i++) {
            free(v->u.object.members[i].key);
            json_free(v->u.object.members[i].value);
        }
        free(v->u.object.members);
        break;
    default:
        break;
    }
    free(v);
}

json_value *json_clone(const json_value *v)
{
    if (!v) {
        return NULL;
    }
    switch (v->type) {
    case JSON_NULL:
        return json_new_null();
    case JSON_BOOL:
        return json_new_bool(v->u.boolean);
    case JSON_NUMBER:
        return json_new_number(v->u.number);
    case JSON_STRING:
        return json_new_string_len(v->u.string.value, v->u.string.len);
    case JSON_ARRAY: {
        json_value *a = json_new_array();
        if (!a) {
            return NULL;
        }
        for (size_t i = 0; i < v->u.array.len; i++) {
            json_array_push(a, json_clone(v->u.array.items[i]));
        }
        return a;
    }
    case JSON_OBJECT: {
        json_value *o = json_new_object();
        if (!o) {
            return NULL;
        }
        for (size_t i = 0; i < v->u.object.len; i++) {
            json_obj_set(o, v->u.object.members[i].key, json_clone(v->u.object.members[i].value));
        }
        return o;
    }
    }
    return NULL;
}

void json_array_push(json_value *arr, json_value *val)
{
    if (!arr || arr->type != JSON_ARRAY) {
        json_free(val);
        return;
    }
    if (arr->u.array.len == arr->u.array.cap) {
        size_t cap = arr->u.array.cap ? arr->u.array.cap * 2 : 8;
        json_value **items = realloc(arr->u.array.items, cap * sizeof(*items));
        if (!items) {
            json_free(val);
            return;
        }
        arr->u.array.items = items;
        arr->u.array.cap = cap;
    }
    arr->u.array.items[arr->u.array.len++] = val;
}

size_t json_array_len(const json_value *arr)
{
    return (arr && arr->type == JSON_ARRAY) ? arr->u.array.len : 0;
}

json_value *json_array_get(const json_value *arr, size_t idx)
{
    if (!arr || arr->type != JSON_ARRAY || idx >= arr->u.array.len) {
        return NULL;
    }
    return arr->u.array.items[idx];
}

json_value *json_obj_get(const json_value *obj, const char *key)
{
    if (!obj || obj->type != JSON_OBJECT || !key) {
        return NULL;
    }
    for (size_t i = 0; i < obj->u.object.len; i++) {
        if (strcmp(obj->u.object.members[i].key, key) == 0) {
            return obj->u.object.members[i].value;
        }
    }
    return NULL;
}

int json_obj_has(const json_value *obj, const char *key)
{
    return json_obj_get(obj, key) != NULL;
}

void json_obj_set(json_value *obj, const char *key, json_value *val)
{
    if (!obj || obj->type != JSON_OBJECT || !key) {
        json_free(val);
        return;
    }
    for (size_t i = 0; i < obj->u.object.len; i++) {
        if (strcmp(obj->u.object.members[i].key, key) == 0) {
            json_free(obj->u.object.members[i].value);
            obj->u.object.members[i].value = val;
            return;
        }
    }
    if (obj->u.object.len == obj->u.object.cap) {
        size_t cap = obj->u.object.cap ? obj->u.object.cap * 2 : 8;
        json_member *members = realloc(obj->u.object.members, cap * sizeof(*members));
        if (!members) {
            json_free(val);
            return;
        }
        obj->u.object.members = members;
        obj->u.object.cap = cap;
    }
    char *k = strdup(key);
    if (!k) {
        json_free(val);
        return;
    }
    obj->u.object.members[obj->u.object.len].key = k;
    obj->u.object.members[obj->u.object.len].value = val;
    obj->u.object.len++;
}

const char *json_obj_get_str(const json_value *obj, const char *key, const char *def)
{
    json_value *v = json_obj_get(obj, key);
    if (v && v->type == JSON_STRING) {
        return v->u.string.value;
    }
    return def;
}

double json_obj_get_num(const json_value *obj, const char *key, double def)
{
    json_value *v = json_obj_get(obj, key);
    if (v && v->type == JSON_NUMBER) {
        return v->u.number;
    }
    return def;
}

int json_obj_get_bool(const json_value *obj, const char *key, int def)
{
    json_value *v = json_obj_get(obj, key);
    if (v && v->type == JSON_BOOL) {
        return v->u.boolean;
    }
    return def;
}

int json_is_string(const json_value *v, const char *s)
{
    return v && v->type == JSON_STRING && strcmp(v->u.string.value, s) == 0;
}

static void write_value(buf_t *out, const json_value *v, int canonical);

static void write_string(buf_t *out, const char *s, size_t len)
{
    static const char hex[] = "0123456789abcdef";
    buf_append_char(out, '"');
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)s[i];
        switch (c) {
        case '"': buf_append_str(out, "\\\""); break;
        case '\\': buf_append_str(out, "\\\\"); break;
        case '\b': buf_append_str(out, "\\b"); break;
        case '\f': buf_append_str(out, "\\f"); break;
        case '\n': buf_append_str(out, "\\n"); break;
        case '\r': buf_append_str(out, "\\r"); break;
        case '\t': buf_append_str(out, "\\t"); break;
        default:
            if (c < 0x20) {
                char esc[7] = {'\\', 'u', '0', '0', hex[c >> 4], hex[c & 0x0f], '\0'};
                buf_append(out, esc, 6);
            } else {
                buf_append_char(out, (char)c);
            }
            break;
        }
    }
    buf_append_char(out, '"');
}

static int member_ptr_cmp(const void *a, const void *b)
{
    const json_member *const *ma = a;
    const json_member *const *mb = b;
    return strcmp((*ma)->key, (*mb)->key);
}

static void write_number(buf_t *out, double n)
{
    if (!isfinite(n)) {
        buf_append_str(out, "null");
        return;
    }
    if (n == 0.0) {
        buf_append_char(out, '0');
        return;
    }
    if (floor(n) == n && n >= -9007199254740992.0 && n <= 9007199254740992.0) {
        buf_appendf(out, "%lld", (long long)n);
    } else {
        buf_appendf(out, "%.17g", n);
    }
}

static void write_value(buf_t *out, const json_value *v, int canonical)
{
    if (!v) {
        buf_append_str(out, "null");
        return;
    }
    switch (v->type) {
    case JSON_NULL:
        buf_append_str(out, "null");
        break;
    case JSON_BOOL:
        buf_append_str(out, v->u.boolean ? "true" : "false");
        break;
    case JSON_NUMBER:
        write_number(out, v->u.number);
        break;
    case JSON_STRING:
        write_string(out, v->u.string.value, v->u.string.len);
        break;
    case JSON_ARRAY:
        buf_append_char(out, '[');
        for (size_t i = 0; i < v->u.array.len; i++) {
            if (i) {
                buf_append_char(out, ',');
            }
            write_value(out, v->u.array.items[i], canonical);
        }
        buf_append_char(out, ']');
        break;
    case JSON_OBJECT: {
        buf_append_char(out, '{');
        size_t n = v->u.object.len;
        if (canonical && n > 1) {
            const json_member **ptrs = malloc(n * sizeof(*ptrs));
            if (ptrs) {
                for (size_t i = 0; i < n; i++) {
                    ptrs[i] = &v->u.object.members[i];
                }
                qsort(ptrs, n, sizeof(*ptrs), member_ptr_cmp);
                for (size_t i = 0; i < n; i++) {
                    if (i) {
                        buf_append_char(out, ',');
                    }
                    write_string(out, ptrs[i]->key, strlen(ptrs[i]->key));
                    buf_append_char(out, ':');
                    write_value(out, ptrs[i]->value, canonical);
                }
                free(ptrs);
                buf_append_char(out, '}');
                break;
            }
        }
        for (size_t i = 0; i < n; i++) {
            if (i) {
                buf_append_char(out, ',');
            }
            write_string(out, v->u.object.members[i].key, strlen(v->u.object.members[i].key));
            buf_append_char(out, ':');
            write_value(out, v->u.object.members[i].value, canonical);
        }
        buf_append_char(out, '}');
        break;
    }
    }
}

void json_write(buf_t *out, const json_value *v)
{
    write_value(out, v, 0);
}

void json_write_canonical(buf_t *out, const json_value *v)
{
    write_value(out, v, 1);
}

char *json_to_string(const json_value *v, size_t *len)
{
    buf_t out;
    buf_init(&out);
    json_write(&out, v);
    return buf_detach(&out, len);
}
