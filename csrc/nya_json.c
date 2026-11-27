#define _POSIX_C_SOURCE 200809L
#include "nya_json.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    const char *p;
    int depth;
    char *err;
    size_t err_cap;
} json_parser;

static void set_err(json_parser *jp, const char *msg) {
    if (jp->err && jp->err_cap > 0 && jp->err[0] == '\0') {
        snprintf(jp->err, jp->err_cap, "%s", msg);
    }
}

static void skip_ws(json_parser *jp) {
    while (*jp->p && (*jp->p == ' ' || *jp->p == '\t' || *jp->p == '\n' || *jp->p == '\r')) {
        jp->p++;
    }
}

static nya_json_val *new_val(nya_json_type t) {
    nya_json_val *v = calloc(1, sizeof(nya_json_val));
    if (v) v->type = t;
    return v;
}

static int hex_val(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static int parse_hex4(const char *p, uint32_t *out) {
    uint32_t v = 0;
    for (int i = 0; i < 4; i++) {
        int h = hex_val(p[i]);
        if (h < 0) return -1;
        v = (v << 4) | (uint32_t)h;
    }
    *out = v;
    return 0;
}

static int append_utf8(nya_buf *b, uint32_t cp) {
    char utf8[4];
    size_t n = 0;
    if (cp <= 0x7F) {
        utf8[0] = (char)cp;
        n = 1;
    } else if (cp <= 0x7FF) {
        utf8[0] = (char)(0xC0 | (cp >> 6));
        utf8[1] = (char)(0x80 | (cp & 0x3F));
        n = 2;
    } else if (cp <= 0xFFFF) {
        utf8[0] = (char)(0xE0 | (cp >> 12));
        utf8[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
        utf8[2] = (char)(0x80 | (cp & 0x3F));
        n = 3;
    } else if (cp <= 0x10FFFF) {
        utf8[0] = (char)(0xF0 | (cp >> 18));
        utf8[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
        utf8[2] = (char)(0x80 | ((cp >> 6) & 0x3F));
        utf8[3] = (char)(0x80 | (cp & 0x3F));
        n = 4;
    } else {
        return -1;
    }
    return nya_buf_append(b, utf8, n);
}

static char *parse_string_raw(json_parser *jp) {
    if (*jp->p != '"') {
        set_err(jp, "expected '\"'");
        return NULL;
    }
    jp->p++;
    nya_buf b;
    nya_buf_init(&b);
    while (*jp->p && *jp->p != '"') {
        unsigned char c = (unsigned char)*jp->p++;
        if (c < 0x20) {
            set_err(jp, "unescaped control character in string");
            nya_buf_free(&b);
            return NULL;
        }
        if (c != '\\') {
            if (nya_buf_append_char(&b, (char)c) != 0) goto oom;
            continue;
        }
        char esc = *jp->p++;
        if (!esc) {
            set_err(jp, "unterminated escape");
            nya_buf_free(&b);
            return NULL;
        }
        switch (esc) {
            case '"':  if (nya_buf_append_char(&b, '"') != 0) goto oom; break;
            case '\\': if (nya_buf_append_char(&b, '\\') != 0) goto oom; break;
            case '/':  if (nya_buf_append_char(&b, '/') != 0) goto oom; break;
            case 'b':  if (nya_buf_append_char(&b, '\b') != 0) goto oom; break;
            case 'f':  if (nya_buf_append_char(&b, '\f') != 0) goto oom; break;
            case 'n':  if (nya_buf_append_char(&b, '\n') != 0) goto oom; break;
            case 'r':  if (nya_buf_append_char(&b, '\r') != 0) goto oom; break;
            case 't':  if (nya_buf_append_char(&b, '\t') != 0) goto oom; break;
            case 'u': {
                uint32_t cp = 0;
                if (parse_hex4(jp->p, &cp) != 0) {
                    set_err(jp, "invalid \\uXXXX escape");
                    nya_buf_free(&b);
                    return NULL;
                }
                jp->p += 4;
                if (cp >= 0xD800 && cp <= 0xDBFF && jp->p[0] == '\\' && jp->p[1] == 'u') {
                    uint32_t low = 0;
                    if (parse_hex4(jp->p + 2, &low) == 0 && low >= 0xDC00 && low <= 0xDFFF) {
                        cp = 0x10000 + (((cp - 0xD800) << 10) | (low - 0xDC00));
                        jp->p += 6;
                    }
                }
                if (append_utf8(&b, cp) != 0) goto oom;
                break;
            }
            default:
                set_err(jp, "invalid string escape");
                nya_buf_free(&b);
                return NULL;
        }
    }
    if (*jp->p != '"') {
        set_err(jp, "unterminated string");
        nya_buf_free(&b);
        return NULL;
    }
    jp->p++;
    return nya_buf_detach(&b, NULL);
oom:
    nya_buf_free(&b);
    set_err(jp, "out of memory");
    return NULL;
}

static nya_json_val *parse_value(json_parser *jp);

static nya_json_val *parse_array(json_parser *jp) {
    jp->p++;
    nya_json_val *v = new_val(NYA_JSON_ARRAY);
    if (!v) return NULL;
    skip_ws(jp);
    if (*jp->p == ']') {
        jp->p++;
        return v;
    }
    while (*jp->p) {
        nya_json_val *item = parse_value(jp);
        if (!item) {
            nya_json_free(v);
            return NULL;
        }
        if (v->u.arr.count == v->u.arr.cap) {
            size_t nc = v->u.arr.cap ? v->u.arr.cap * 2 : 8;
            nya_json_val **ni = realloc(v->u.arr.items, nc * sizeof(nya_json_val *));
            if (!ni) {
                nya_json_free(item);
                nya_json_free(v);
                return NULL;
            }
            v->u.arr.items = ni;
            v->u.arr.cap = nc;
        }
        v->u.arr.items[v->u.arr.count++] = item;
        skip_ws(jp);
        if (*jp->p == ',') {
            jp->p++;
            skip_ws(jp);
        } else if (*jp->p == ']') {
            jp->p++;
            return v;
        } else {
            set_err(jp, "expected ',' or ']' in array");
            nya_json_free(v);
            return NULL;
        }
    }
    set_err(jp, "unterminated array");
    nya_json_free(v);
    return NULL;
}

static nya_json_val *parse_object(json_parser *jp) {
    jp->p++;
    nya_json_val *v = new_val(NYA_JSON_OBJ);
    if (!v) return NULL;
    skip_ws(jp);
    if (*jp->p == '}') {
        jp->p++;
        return v;
    }
    while (*jp->p) {
        skip_ws(jp);
        char *key = parse_string_raw(jp);
        if (!key) {
            nya_json_free(v);
            return NULL;
        }
        skip_ws(jp);
        if (*jp->p != ':') {
            free(key);
            set_err(jp, "expected ':' in object");
            nya_json_free(v);
            return NULL;
        }
        jp->p++;
        nya_json_val *val = parse_value(jp);
        if (!val) {
            free(key);
            nya_json_free(v);
            return NULL;
        }
        if (v->u.obj.count == v->u.obj.cap) {
            size_t nc = v->u.obj.cap ? v->u.obj.cap * 2 : 8;
            nya_json_kv *ne = realloc(v->u.obj.entries, nc * sizeof(nya_json_kv));
            if (!ne) {
                free(key);
                nya_json_free(val);
                nya_json_free(v);
                return NULL;
            }
            v->u.obj.entries = ne;
            v->u.obj.cap = nc;
        }
        v->u.obj.entries[v->u.obj.count].key = key;
        v->u.obj.entries[v->u.obj.count].val = val;
        v->u.obj.count++;
        skip_ws(jp);
        if (*jp->p == ',') {
            jp->p++;
            skip_ws(jp);
        } else if (*jp->p == '}') {
            jp->p++;
            return v;
        } else {
            set_err(jp, "expected ',' or '}' in object");
            nya_json_free(v);
            return NULL;
        }
    }
    set_err(jp, "unterminated object");
    nya_json_free(v);
    return NULL;
}

static nya_json_val *parse_value(json_parser *jp) {
    if (jp->depth > 128) {
        set_err(jp, "max JSON nesting depth exceeded");
        return NULL;
    }
    skip_ws(jp);
    char c = *jp->p;
    if (!c) {
        set_err(jp, "unexpected end of input");
        return NULL;
    }
    jp->depth++;
    nya_json_val *res = NULL;
    if (c == '"') {
        char *s = parse_string_raw(jp);
        if (s) {
            res = new_val(NYA_JSON_STR);
            if (res) res->u.string = s;
            else free(s);
        }
    } else if (c == '{') {
        res = parse_object(jp);
    } else if (c == '[') {
        res = parse_array(jp);
    } else if (strncmp(jp->p, "null", 4) == 0) {
        jp->p += 4;
        res = new_val(NYA_JSON_NULL);
    } else if (strncmp(jp->p, "true", 4) == 0) {
        jp->p += 4;
        res = new_val(NYA_JSON_BOOL);
        if (res) res->u.boolean = 1;
    } else if (strncmp(jp->p, "false", 5) == 0) {
        jp->p += 5;
        res = new_val(NYA_JSON_BOOL);
        if (res) res->u.boolean = 0;
    } else if (c == '-' || isdigit((unsigned char)c)) {
        char *endp = NULL;
        double num = strtod(jp->p, &endp);
        if (endp == jp->p || !isfinite(num)) {
            set_err(jp, "invalid number");
        } else {
            jp->p = endp;
            res = new_val(NYA_JSON_NUM);
            if (res) res->u.number = num;
        }
    } else {
        set_err(jp, "unexpected token");
    }
    jp->depth--;
    return res;
}

nya_json_val *nya_json_parse(const char *text, char *err_buf, size_t err_cap) {
    if (err_buf && err_cap > 0) err_buf[0] = '\0';
    if (!text) {
        if (err_buf && err_cap > 0) snprintf(err_buf, err_cap, "NULL input");
        return NULL;
    }
    json_parser jp = { .p = text, .depth = 0, .err = err_buf, .err_cap = err_cap };
    nya_json_val *v = parse_value(&jp);
    if (!v) return NULL;
    skip_ws(&jp);
    if (*jp.p != '\0') {
        set_err(&jp, "trailing characters after JSON value");
        nya_json_free(v);
        return NULL;
    }
    return v;
}

void nya_json_free(nya_json_val *v) {
    if (!v) return;
    switch (v->type) {
        case NYA_JSON_STR:
            free(v->u.string);
            break;
        case NYA_JSON_ARRAY:
            for (size_t i = 0; i < v->u.arr.count; i++) {
                nya_json_free(v->u.arr.items[i]);
            }
            free(v->u.arr.items);
            break;
        case NYA_JSON_OBJ:
            for (size_t i = 0; i < v->u.obj.count; i++) {
                free(v->u.obj.entries[i].key);
                nya_json_free(v->u.obj.entries[i].val);
            }
            free(v->u.obj.entries);
            break;
        default:
            break;
    }
    free(v);
}

const nya_json_val *nya_json_get(const nya_json_val *obj, const char *key) {
    if (!obj || obj->type != NYA_JSON_OBJ || !key) return NULL;
    for (size_t i = 0; i < obj->u.obj.count; i++) {
        if (strcmp(obj->u.obj.entries[i].key, key) == 0) {
            return obj->u.obj.entries[i].val;
        }
    }
    return NULL;
}

const char *nya_json_get_str(const nya_json_val *obj, const char *key) {
    const nya_json_val *v = nya_json_get(obj, key);
    if (v && v->type == NYA_JSON_STR) return v->u.string;
    return NULL;
}

double nya_json_get_num(const nya_json_val *obj, const char *key, double def) {
    const nya_json_val *v = nya_json_get(obj, key);
    if (v && v->type == NYA_JSON_NUM) return v->u.number;
    return def;
}

int nya_json_get_bool(const nya_json_val *obj, const char *key, int def) {
    const nya_json_val *v = nya_json_get(obj, key);
    if (v && v->type == NYA_JSON_BOOL) return v->u.boolean;
    return def;
}

const nya_json_val *nya_json_arr_get(const nya_json_val *arr, size_t idx) {
    if (!arr || arr->type != NYA_JSON_ARRAY || idx >= arr->u.arr.count) return NULL;
    return arr->u.arr.items[idx];
}

size_t nya_json_arr_len(const nya_json_val *arr) {
    if (!arr || arr->type != NYA_JSON_ARRAY) return 0;
    return arr->u.arr.count;
}

static int stringify_indent(nya_buf *out, int indent) {
    for (int i = 0; i < indent; i++) {
        if (nya_buf_append_str(out, "  ") != 0) return -1;
    }
    return 0;
}

int nya_json_stringify(const nya_json_val *v, nya_buf *out, int pretty, int indent) {
    if (!v || !out) return -1;
    switch (v->type) {
        case NYA_JSON_NULL:
            return nya_buf_append_str(out, "null");
        case NYA_JSON_BOOL:
            return nya_buf_append_str(out, v->u.boolean ? "true" : "false");
        case NYA_JSON_NUM: {
            double d = v->u.number;
            if (d == (double)(long long)d && fabs(d) < 1e15) {
                return nya_buf_appendf(out, "%lld", (long long)d);
            }
            return nya_buf_appendf(out, "%.15g", d);
        }
        case NYA_JSON_STR:
            return nya_buf_append_json_str(out, v->u.string);
        case NYA_JSON_ARRAY:
            if (v->u.arr.count == 0) return nya_buf_append_str(out, "[]");
            if (nya_buf_append_char(out, '[') != 0) return -1;
            for (size_t i = 0; i < v->u.arr.count; i++) {
                if (i > 0 && nya_buf_append_char(out, ',') != 0) return -1;
                if (pretty) {
                    if (nya_buf_append_char(out, '\n') != 0) return -1;
                    if (stringify_indent(out, indent + 1) != 0) return -1;
                }
                if (nya_json_stringify(v->u.arr.items[i], out, pretty, indent + 1) != 0) return -1;
            }
            if (pretty) {
                if (nya_buf_append_char(out, '\n') != 0) return -1;
                if (stringify_indent(out, indent) != 0) return -1;
            }
            return nya_buf_append_char(out, ']');
        case NYA_JSON_OBJ:
            if (v->u.obj.count == 0) return nya_buf_append_str(out, "{}");
            if (nya_buf_append_char(out, '{') != 0) return -1;
            for (size_t i = 0; i < v->u.obj.count; i++) {
                if (i > 0 && nya_buf_append_char(out, ',') != 0) return -1;
                if (pretty) {
                    if (nya_buf_append_char(out, '\n') != 0) return -1;
                    if (stringify_indent(out, indent + 1) != 0) return -1;
                }
                if (nya_buf_append_json_str(out, v->u.obj.entries[i].key) != 0) return -1;
                if (nya_buf_append_str(out, pretty ? ": " : ":") != 0) return -1;
                if (nya_json_stringify(v->u.obj.entries[i].val, out, pretty, indent + 1) != 0) return -1;
            }
            if (pretty) {
                if (nya_buf_append_char(out, '\n') != 0) return -1;
                if (stringify_indent(out, indent) != 0) return -1;
            }
            return nya_buf_append_char(out, '}');
    }
    return -1;
}
