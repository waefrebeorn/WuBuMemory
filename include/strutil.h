#ifndef WUBU_STRUTIL_H
#define WUBU_STRUTIL_H

#include <stddef.h>
#include <stdint.h>

char *wu_strdup(const char *s);
char *wu_strndup(const char *s, size_t n);
void wu_trim(char *s);
int wu_str_eq_nocase(const char *a, const char *b);
int wu_contains_nocase(const char *haystack, const char *needle);
char *wu_url_decode(const char *s, size_t len);
char *wu_html_escape(const char *s);
char *wu_xml_escape(const char *s);
char *wu_safe_filename(const char *s);
void wu_utf8_truncate(const char *s, size_t max_bytes, char *out, size_t out_cap);
int wu_parse_ll(const char *s, long long *out);
int wu_parse_double(const char *s, double *out);
size_t wu_count_substr(const char *haystack, const char *needle);
uint64_t wu_fnv1a(const char *s);
size_t wu_token_set_overlap(const char *a, const char *b);

#endif
