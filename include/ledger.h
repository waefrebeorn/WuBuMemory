#ifndef WUBU_LEDGER_H
#define WUBU_LEDGER_H

#include "json.h"

typedef struct ledger ledger_t;

ledger_t *ledger_open(const char *path, char **err);
void ledger_close(ledger_t *l);
const char *ledger_last_hash(const ledger_t *l);
long long ledger_last_seq(const ledger_t *l);
int ledger_append(ledger_t *l, const char *event, const json_value *data,
                  json_value **entry_out, char **err);
int ledger_verify_file(const char *path, char **err);
json_value *ledger_redact_json(const json_value *v);
char *ledger_redact_string(const char *s);

#endif
