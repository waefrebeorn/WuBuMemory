#ifndef WUBU_DATE_H
#define WUBU_DATE_H

#include <stddef.h>

void date_now_iso8601(char out[32]);
int date_is_iso8601(const char *s);
int date_parse_day(const char *s, int *y, int *m, int *d);
int date_add_days(int y, int m, int d, int days, char out[11]);
int date_resolve_relative(const char *query, const char *reference,
                          char *resolved_out, size_t resolved_cap,
                          char *matched_out, size_t matched_cap);

#endif
