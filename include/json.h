#ifndef WUBU_JSON_H
#define WUBU_JSON_H

#include <stddef.h>
#include "buffer.h"

typedef enum {
    JSON_NULL,
    JSON_BOOL,
    JSON_NUMBER,
    JSON_STRING,
    JSON_ARRAY,
    JSON_OBJECT
} json_type;

typedef struct json_value json_value;

typedef struct {
    char *key;
    json_value *value;
} json_member;

struct json_value {
    json_type type;
    union {
        int boolean;
        double number;
        struct {
            char *value;
            size_t len;
        } string;
        struct {
            json_value **items;
            size_t len;
            size_t cap;
        } array;
        struct {
            json_member *members;
            size_t len;
            size_t cap;
        } object;
    } u;
};

json_value *json_parse(const char *text, size_t len, char **error);
void json_free(json_value *v);

json_value *json_new_null(void);
json_value *json_new_bool(int b);
json_value *json_new_number(double n);
json_value *json_new_string(const char *s);
json_value *json_new_string_len(const char *s, size_t len);
json_value *json_new_array(void);
json_value *json_new_object(void);
json_value *json_clone(const json_value *v);

void json_array_push(json_value *arr, json_value *val);
size_t json_array_len(const json_value *arr);
json_value *json_array_get(const json_value *arr, size_t idx);
void json_obj_set(json_value *obj, const char *key, json_value *val);
json_value *json_obj_get(const json_value *obj, const char *key);
int json_obj_has(const json_value *obj, const char *key);
const char *json_obj_get_str(const json_value *obj, const char *key, const char *def);
double json_obj_get_num(const json_value *obj, const char *key, double def);
int json_obj_get_bool(const json_value *obj, const char *key, int def);

void json_write(buf_t *out, const json_value *v);
void json_write_canonical(buf_t *out, const json_value *v);
char *json_to_string(const json_value *v, size_t *len);
int json_is_string(const json_value *v, const char *s);

#endif
