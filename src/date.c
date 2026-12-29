#include "date.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static int is_leap(int y)
{
    return (y % 4 == 0 && y % 100 != 0) || (y % 400 == 0);
}

static int days_in_month(int y, int m)
{
    static const int dim[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (m < 1 || m > 12) {
        return 0;
    }
    if (m == 2 && is_leap(y)) {
        return 29;
    }
    return dim[m - 1];
}

void date_now_iso8601(char out[32])
{
    time_t now = time(NULL);
    struct tm tm;
    gmtime_r(&now, &tm);
    strftime(out, 32, "%Y-%m-%dT%H:%M:%SZ", &tm);
}

static int parse_uint(const char *s, int digits, int *out)
{
    int v = 0;
    for (int i = 0; i < digits; i++) {
        if (!isdigit((unsigned char)s[i])) {
            return -1;
        }
        v = v * 10 + (s[i] - '0');
    }
    *out = v;
    return 0;
}

int date_parse_day(const char *s, int *y, int *m, int *d)
{
    if (!s || strlen(s) < 10) {
        return -1;
    }
    int yy, mm, dd;
    if (parse_uint(s, 4, &yy) != 0 || s[4] != '-' ||
        parse_uint(s + 5, 2, &mm) != 0 || s[7] != '-' ||
        parse_uint(s + 8, 2, &dd) != 0) {
        return -1;
    }
    if (yy < 1 || mm < 1 || mm > 12 || dd < 1 || dd > days_in_month(yy, mm)) {
        return -1;
    }
    if (y) *y = yy;
    if (m) *m = mm;
    if (d) *d = dd;
    return 0;
}

static long days_from_civil(int y, int m, int d)
{
    y -= m <= 2;
    long era = (y >= 0 ? y : y - 399) / 400;
    unsigned yoe = (unsigned)(y - era * 400);
    unsigned doy = (unsigned)((153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1);
    unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + (long)doe - 719468;
}

static void civil_from_days(long z, int *y, int *m, int *d)
{
    z += 719468;
    long era = (z >= 0 ? z : z - 146096) / 146097;
    unsigned doe = (unsigned)(z - era * 146097);
    unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    long yy = (long)yoe + era * 400;
    unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    unsigned mp = (5 * doy + 2) / 153;
    unsigned dd = doy - (153 * mp + 2) / 5 + 1;
    unsigned mm = mp + (mp < 10 ? 3 : -9);
    yy += (mm <= 2);
    *y = (int)yy;
    *m = (int)mm;
    *d = (int)dd;
}

int date_add_days(int y, int m, int d, int days, char out[11])
{
    if (y < 1 || m < 1 || m > 12 || d < 1 || d > days_in_month(y, m)) {
        return -1;
    }
    long z = days_from_civil(y, m, d) + days;
    int yy, mm, dd;
    civil_from_days(z, &yy, &mm, &dd);
    if (yy < 1 || yy > 9999) {
        return -1;
    }
    snprintf(out, 11, "%04d-%02d-%02d", yy, mm, dd);
    return 0;
}

int date_is_iso8601(const char *s)
{
    if (!s) {
        return 0;
    }
    size_t n = strlen(s);
    if (n != 10 && n != 20) {
        return 0;
    }
    int y, m, d;
    if (date_parse_day(s, &y, &m, &d) != 0) {
        return 0;
    }
    if (n == 10) {
        return 1;
    }
    if (s[10] != 'T' || s[13] != ':' || s[16] != ':' || s[19] != 'Z') {
        return 0;
    }
    int hh, mi, ss;
    if (parse_uint(s + 11, 2, &hh) != 0 ||
        parse_uint(s + 14, 2, &mi) != 0 ||
        parse_uint(s + 17, 2, &ss) != 0) {
        return 0;
    }
    return hh <= 23 && mi <= 59 && ss <= 60;
}

static void lower_copy(const char *s, char *out, size_t cap)
{
    size_t i = 0;
    if (!s) {
        out[0] = '\0';
        return;
    }
    for (; s[i] && i + 1 < cap; i++) {
        out[i] = (char)tolower((unsigned char)s[i]);
    }
    out[i] = '\0';
}

int date_resolve_relative(const char *query, const char *reference,
                          char *resolved_out, size_t resolved_cap,
                          char *matched_out, size_t matched_cap)
{
    if (resolved_out && resolved_cap) resolved_out[0] = '\0';
    if (matched_out && matched_cap) matched_out[0] = '\0';
    if (!query || !reference || !date_is_iso8601(reference)) {
        return -1;
    }
    if (strlen(reference) != 10) {
        return -1;
    }
    int y, m, d;
    if (date_parse_day(reference, &y, &m, &d) != 0) {
        return -1;
    }
    char q[2048];
    lower_copy(query, q, sizeof(q));
    struct { const char *phrase; int delta; } fixed[] = {
        {"today", 0}, {"yesterday", -1}, {"tomorrow", 1},
        {"last week", -7}, {"last month", -30}, {"last year", -365}
    };
    for (size_t i = 0; i < sizeof(fixed) / sizeof(fixed[0]); i++) {
        const char *hit = strstr(q, fixed[i].phrase);
        if (hit) {
            if (date_add_days(y, m, d, fixed[i].delta, resolved_out) != 0) {
                return -1;
            }
            if (matched_out && matched_cap) {
                snprintf(matched_out, matched_cap, "%s", fixed[i].phrase);
            }
            return 1;
        }
    }
    const char *p = q;
    while (*p) {
        if (isdigit((unsigned char)*p)) {
            char *end = NULL;
            long n = strtol(p, &end, 10);
            if (end != p && n > 0 && n < 100000) {
                const char *rest = end;
                while (*rest == ' ') rest++;
                const char *unit = NULL;
                int mult = 0;
                if (strncmp(rest, "day", 3) == 0) { unit = "days"; mult = 1; }
                else if (strncmp(rest, "week", 4) == 0) { unit = "weeks"; mult = 7; }
                else if (strncmp(rest, "month", 5) == 0) { unit = "months"; mult = 30; }
                else if (strncmp(rest, "year", 4) == 0) { unit = "years"; mult = 365; }
                if (mult > 0) {
                    const char *after = rest;
                    while (*after && isalpha((unsigned char)*after)) after++;
                    while (*after == ' ') after++;
                    if (strncmp(after, "ago", 3) == 0 || strncmp(after, "before", 6) == 0) {
                        int delta = (int)(-n * mult);
                        if (date_add_days(y, m, d, delta, resolved_out) != 0) {
                            return -1;
                        }
                        if (matched_out && matched_cap) {
                            snprintf(matched_out, matched_cap, "%ld %s ago", n, unit);
                        }
                        return 1;
                    }
                }
            }
        }
        p++;
    }
    return 0;
}
