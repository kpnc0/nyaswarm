#ifndef NYA_JSON_H
#define NYA_JSON_H

#include "nya_buf.h"
#include <stddef.h>

typedef enum {
    NYA_JSON_NULL = 0,
    NYA_JSON_BOOL,
    NYA_JSON_NUM,
    NYA_JSON_STR,
    NYA_JSON_ARRAY,
    NYA_JSON_OBJ
} nya_json_type;

typedef struct nya_json_val nya_json_val;

typedef struct {
    char *key;
    nya_json_val *val;
} nya_json_kv;

struct nya_json_val {
    nya_json_type type;
    union {
        int boolean;
        double number;
        char *string;
        struct {
            nya_json_val **items;
            size_t count;
            size_t cap;
        } arr;
        struct {
            nya_json_kv *entries;
            size_t count;
            size_t cap;
        } obj;
    } u;
};

nya_json_val *nya_json_parse(const char *text, char *err_buf, size_t err_cap);
void nya_json_free(nya_json_val *v);

const nya_json_val *nya_json_get(const nya_json_val *obj, const char *key);
const char *nya_json_get_str(const nya_json_val *obj, const char *key);
double nya_json_get_num(const nya_json_val *obj, const char *key, double def);
int nya_json_get_bool(const nya_json_val *obj, const char *key, int def);
const nya_json_val *nya_json_arr_get(const nya_json_val *arr, size_t idx);
size_t nya_json_arr_len(const nya_json_val *arr);

int nya_json_stringify(const nya_json_val *v, nya_buf *out, int pretty, int indent);

#endif
