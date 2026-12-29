#include "strutil.h"
#include <ctype.h>
#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

char *wu_strdup(const char *s)
{
    if (!s) {
        s = "";
    }
    size_t n = strlen(s);
    char *out = malloc(n + 1);
    if (out) {
        memcpy(out, s, n + 1);
    }
    return out;
}

char *wu_strndup(const char *s, size_t n)
{
    char *out = malloc(n + 1);
    if (!out) {
        return NULL;
    }
    if (n > 0 && s) {
        memcpy(out, s, n);
    }
    out[n] = '\0';
    return out;
}

void wu_trim(char *s)
{
    if (!s) {
        return;
    }
    char *start = s;
    while (*start && isspace((unsigned char)*start)) {
        start++;
    }
    if (start != s) {
        memmove(s, start, strlen(start) + 1);
    }
    size_t n = strlen(s);
    while (n > 0 && isspace((unsigned char)s[n - 1])) {
        s[--n] = '\0';
    }
}

int wu_str_eq_nocase(const char *a, const char *b)
{
    if (!a || !b) {
        return 0;
    }
    while (*a && *b) {
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) {
            return 0;
        }
        a++;
        b++;
    }
    return *a == '\0' && *b == '\0';
}

int wu_contains_nocase(const char *haystack, const char *needle)
{
    if (!haystack || !needle || !*needle) {
        return 0;
    }
    size_t nlen = strlen(needle);
    for (const char *p = haystack; *p; p++) {
        size_t i = 0;
        while (i < nlen && p[i] &&
               tolower((unsigned char)p[i]) == tolower((unsigned char)needle[i])) {
            i++;
        }
        if (i == nlen) {
            return 1;
        }
    }
    return 0;
}

static int hex_val(char c)
{
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    return -1;
}

char *wu_url_decode(const char *s, size_t len)
{
    char *out = malloc(len + 1);
    if (!out) {
        return NULL;
    }
    size_t j = 0;
    for (size_t i = 0; i < len; i++) {
        if (s[i] == '%') {
            if (i + 2 >= len) {
                free(out);
                return NULL;
            }
            int hi = hex_val(s[i + 1]);
            int lo = hex_val(s[i + 2]);
            if (hi < 0 || lo < 0) {
                free(out);
                return NULL;
            }
            out[j++] = (char)((hi << 4) | lo);
            i += 2;
        } else {
            out[j++] = s[i];
        }
    }
    out[j] = '\0';
    return out;
}

char *wu_html_escape(const char *s)
{
    if (!s) {
        return wu_strdup("");
    }
    size_t n = 0;
    for (const char *p = s; *p; p++) {
        switch (*p) {
        case '&': case '<': case '>': case '"': case '\'': n += 5; break;
        default: n += 1; break;
        }
    }
    char *out = malloc(n + 1);
    if (!out) {
        return NULL;
    }
    char *q = out;
    for (const char *p = s; *p; p++) {
        switch (*p) {
        case '&': memcpy(q, "&amp;", 5); q += 5; break;
        case '<': memcpy(q, "&lt;", 4); q += 4; break;
        case '>': memcpy(q, "&gt;", 4); q += 4; break;
        case '"': memcpy(q, "&quot;", 6); q += 6; break;
        case '\'': memcpy(q, "&#39;", 5); q += 5; break;
        default: *q++ = *p; break;
        }
    }
    *q = '\0';
    return out;
}

char *wu_xml_escape(const char *s)
{
    return wu_html_escape(s);
}

char *wu_safe_filename(const char *s)
{
    if (!s || !*s) {
        return wu_strdup("item");
    }
    size_t n = strlen(s);
    char *out = malloc(n + 1);
    if (!out) {
        return NULL;
    }
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        if (isalnum(c) || c == '-' || c == '_' || c == '.') {
            out[i] = (char)c;
        } else {
            out[i] = '_';
        }
    }
    out[n] = '\0';
    if (strcmp(out, ".") == 0 || strcmp(out, "..") == 0) {
        free(out);
        return wu_strdup("item");
    }
    if (n > 100) {
        out[100] = '\0';
    }
    return out;
}

void wu_utf8_truncate(const char *s, size_t max_bytes, char *out, size_t out_cap)
{
    if (out_cap == 0) {
        return;
    }
    if (!s) {
        out[0] = '\0';
        return;
    }
    size_t n = strlen(s);
    if (n <= max_bytes && n + 1 <= out_cap) {
        memcpy(out, s, n + 1);
        return;
    }
    size_t take = max_bytes;
    if (take > out_cap - 1) {
        take = out_cap - 1;
    }
    while (take > 0 && ((unsigned char)s[take] & 0xc0u) == 0x80u) {
        take--;
    }
    size_t prefix = take;
    size_t suffix = 0;
    const char *dots = "...";
    if (out_cap > take + 1 + 3) {
        suffix = 3;
    }
    if (take > 0) {
        memcpy(out, s, take);
    }
    if (suffix && prefix + suffix < out_cap) {
        memcpy(out + take, dots, suffix);
        take += suffix;
    }
    out[take] = '\0';
}

int wu_parse_ll(const char *s, long long *out)
{
    if (!s || !*s) {
        return -1;
    }
    errno = 0;
    char *end = NULL;
    long long v = strtoll(s, &end, 10);
    if (errno != 0 || !end || *end != '\0') {
        return -1;
    }
    *out = v;
    return 0;
}

int wu_parse_double(const char *s, double *out)
{
    if (!s || !*s) {
        return -1;
    }
    errno = 0;
    char *end = NULL;
    double v = strtod(s, &end);
    if (errno != 0 || !end || *end != '\0' || !isfinite(v)) {
        return -1;
    }
    *out = v;
    return 0;
}

size_t wu_count_substr(const char *haystack, const char *needle)
{
    if (!haystack || !needle || !*needle) {
        return 0;
    }
    size_t count = 0;
    size_t nlen = strlen(needle);
    const char *p = haystack;
    while ((p = strstr(p, needle)) != NULL) {
        count++;
        p += nlen;
    }
    return count;
}

uint64_t wu_fnv1a(const char *s)
{
    uint64_t h = 1469598103934665603ull;
    for (const unsigned char *p = (const unsigned char *)(s ? s : ""); *p; p++) {
        h ^= (uint64_t)*p;
        h *= 1099511628211ull;
    }
    return h;
}

#define TOKEN_MAX 128
#define TOKEN_LEN 32

static size_t tokenize(const char *s, char tokens[TOKEN_MAX][TOKEN_LEN])
{
    size_t count = 0;
    if (!s) {
        return 0;
    }
    for (const char *p = s; *p && count < TOKEN_MAX;) {
        while (*p && !isalnum((unsigned char)*p)) {
            p++;
        }
        if (!*p) {
            break;
        }
        size_t len = 0;
        while (*p && isalnum((unsigned char)*p)) {
            if (len < TOKEN_LEN - 1) {
                tokens[count][len++] = (char)tolower((unsigned char)*p);
            }
            p++;
        }
        tokens[count][len] = '\0';
        if (len > 0) {
            count++;
        }
    }
    return count;
}

size_t wu_token_set_overlap(const char *a, const char *b)
{
    char ta[TOKEN_MAX][TOKEN_LEN];
    char tb[TOKEN_MAX][TOKEN_LEN];
    size_t na = tokenize(a, ta);
    size_t nb = tokenize(b, tb);
    if (na == 0 || nb == 0) {
        return 0;
    }
    size_t inter = 0;
    for (size_t i = 0; i < na; i++) {
        for (size_t j = 0; j < nb; j++) {
            if (strcmp(ta[i], tb[j]) == 0) {
                inter++;
                break;
            }
        }
    }
    size_t uni = na + nb - inter;
    return uni ? (inter * 1000u) / uni : 0;
}
