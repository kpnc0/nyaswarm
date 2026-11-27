#define _POSIX_C_SOURCE 200809L
#include "nya_buf.h"

#include <ctype.h>
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

void nya_buf_init(nya_buf *b) {
    b->data = NULL;
    b->len = 0;
    b->cap = 0;
}

void nya_buf_free(nya_buf *b) {
    if (!b) return;
    free(b->data);
    b->data = NULL;
    b->len = 0;
    b->cap = 0;
}

void nya_buf_clear(nya_buf *b) {
    if (!b) return;
    b->len = 0;
    if (b->data) b->data[0] = '\0';
}

int nya_buf_reserve(nya_buf *b, size_t extra) {
    if (!b) return -1;
    if (extra > SIZE_MAX - b->len - 1) return -1;
    size_t needed = b->len + extra + 1;
    if (needed <= b->cap) return 0;
    size_t new_cap = b->cap ? b->cap : 256;
    while (new_cap < needed) {
        if (new_cap > SIZE_MAX / 2) {
            new_cap = needed;
            break;
        }
        new_cap *= 2;
    }
    char *p = realloc(b->data, new_cap);
    if (!p) return -1;
    b->data = p;
    b->cap = new_cap;
    if (b->len == 0) b->data[0] = '\0';
    return 0;
}

int nya_buf_append(nya_buf *b, const void *src, size_t n) {
    if (!b) return -1;
    if (n == 0) return nya_buf_reserve(b, 0);
    if (!src) return -1;
    if (nya_buf_reserve(b, n) != 0) return -1;
    memcpy(b->data + b->len, src, n);
    b->len += n;
    b->data[b->len] = '\0';
    return 0;
}

int nya_buf_append_str(nya_buf *b, const char *s) {
    if (!s) return 0;
    return nya_buf_append(b, s, strlen(s));
}

int nya_buf_append_char(nya_buf *b, char c) {
    return nya_buf_append(b, &c, 1);
}

int nya_buf_appendf(nya_buf *b, const char *fmt, ...) {
    va_list ap, ap_copy;
    va_start(ap, fmt);
    va_copy(ap_copy, ap);
    int n = vsnprintf(NULL, 0, fmt, ap);
    va_end(ap);
    if (n < 0) {
        va_end(ap_copy);
        return -1;
    }
    if (nya_buf_reserve(b, (size_t)n) != 0) {
        va_end(ap_copy);
        return -1;
    }
    vsnprintf(b->data + b->len, (size_t)n + 1, fmt, ap_copy);
    va_end(ap_copy);
    b->len += (size_t)n;
    return 0;
}

int nya_buf_append_json_str(nya_buf *b, const char *s) {
    if (nya_buf_append_char(b, '"') != 0) return -1;
    if (s) {
        for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
            unsigned char c = *p;
            switch (c) {
                case '"':  if (nya_buf_append_str(b, "\\\"") != 0) return -1; break;
                case '\\': if (nya_buf_append_str(b, "\\\\") != 0) return -1; break;
                case '\b': if (nya_buf_append_str(b, "\\b") != 0) return -1; break;
                case '\f': if (nya_buf_append_str(b, "\\f") != 0) return -1; break;
                case '\n': if (nya_buf_append_str(b, "\\n") != 0) return -1; break;
                case '\r': if (nya_buf_append_str(b, "\\r") != 0) return -1; break;
                case '\t': if (nya_buf_append_str(b, "\\t") != 0) return -1; break;
                default:
                    if (c < 0x20) {
                        if (nya_buf_appendf(b, "\\u%04x", (unsigned)c) != 0) return -1;
                    } else {
                        if (nya_buf_append_char(b, (char)c) != 0) return -1;
                    }
                    break;
            }
        }
    }
    return nya_buf_append_char(b, '"');
}

int nya_buf_append_base64(nya_buf *b, const uint8_t *bytes, size_t len) {
    static const char tbl[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    size_t out_len = ((len + 2) / 3) * 4;
    if (nya_buf_reserve(b, out_len) != 0) return -1;
    for (size_t i = 0; i < len; i += 3) {
        uint32_t v = ((uint32_t)bytes[i]) << 16;
        if (i + 1 < len) v |= ((uint32_t)bytes[i + 1]) << 8;
        if (i + 2 < len) v |= (uint32_t)bytes[i + 2];
        b->data[b->len++] = tbl[(v >> 18) & 0x3F];
        b->data[b->len++] = tbl[(v >> 12) & 0x3F];
        b->data[b->len++] = (i + 1 < len) ? tbl[(v >> 6) & 0x3F] : '=';
        b->data[b->len++] = (i + 2 < len) ? tbl[v & 0x3F] : '=';
    }
    b->data[b->len] = '\0';
    return 0;
}

char *nya_buf_detach(nya_buf *b, size_t *out_len) {
    if (!b) return NULL;
    if (!b->data) {
        b->data = calloc(1, 1);
        b->cap = b->data ? 1 : 0;
    }
    char *res = b->data;
    if (out_len) *out_len = b->len;
    b->data = NULL;
    b->len = 0;
    b->cap = 0;
    return res;
}

char *nya_strdup(const char *s) {
    if (!s) return NULL;
    size_t n = strlen(s);
    char *p = malloc(n + 1);
    if (!p) return NULL;
    memcpy(p, s, n + 1);
    return p;
}

char *nya_strndup(const char *s, size_t n) {
    if (!s) return NULL;
    size_t len = 0;
    while (len < n && s[len]) len++;
    char *p = malloc(len + 1);
    if (!p) return NULL;
    memcpy(p, s, len);
    p[len] = '\0';
    return p;
}

int nya_strcasecmp(const char *a, const char *b) {
    if (!a && !b) return 0;
    if (!a) return -1;
    if (!b) return 1;
    while (*a && *b) {
        int ca = tolower((unsigned char)*a);
        int cb = tolower((unsigned char)*b);
        if (ca != cb) return ca - cb;
        a++;
        b++;
    }
    return tolower((unsigned char)*a) - tolower((unsigned char)*b);
}

const char *nya_strcasestr(const char *haystack, const char *needle) {
    if (!haystack || !needle) return NULL;
    if (!*needle) return haystack;
    size_t nlen = strlen(needle);
    for (const char *h = haystack; *h; h++) {
        size_t i = 0;
        while (i < nlen && h[i] &&
               tolower((unsigned char)h[i]) == tolower((unsigned char)needle[i])) {
            i++;
        }
        if (i == nlen) return h;
    }
    return NULL;
}

int nya_load_file(const char *path, char **out_data, size_t *out_len) {
    if (!path || !out_data) return -1;
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    nya_buf b;
    nya_buf_init(&b);
    char tmp[8192];
    size_t r;
    while ((r = fread(tmp, 1, sizeof(tmp), f)) > 0) {
        if (nya_buf_append(&b, tmp, r) != 0) {
            nya_buf_free(&b);
            fclose(f);
            return -1;
        }
    }
    if (ferror(f)) {
        nya_buf_free(&b);
        fclose(f);
        return -1;
    }
    fclose(f);
    *out_data = nya_buf_detach(&b, out_len);
    return *out_data ? 0 : -1;
}

int nya_write_file_atomic(const char *path, const void *data, size_t len) {
    if (!path) return -1;
    nya_buf tmppath;
    nya_buf_init(&tmppath);
    if (nya_buf_appendf(&tmppath, "%s.tmp.%ld", path, (long)getpid()) != 0) {
        nya_buf_free(&tmppath);
        return -1;
    }
    FILE *f = fopen(tmppath.data, "wb");
    if (!f) {
        nya_buf_free(&tmppath);
        return -1;
    }
    if (len > 0 && fwrite(data, 1, len, f) != len) {
        fclose(f);
        unlink(tmppath.data);
        nya_buf_free(&tmppath);
        return -1;
    }
    fflush(f);
    fsync(fileno(f));
    fclose(f);
    if (rename(tmppath.data, path) != 0) {
        unlink(tmppath.data);
        nya_buf_free(&tmppath);
        return -1;
    }
    nya_buf_free(&tmppath);
    return 0;
}

int nya_ensure_dir(const char *path) {
    if (!path || !*path) return -1;
    char *copy = nya_strdup(path);
    if (!copy) return -1;
    size_t len = strlen(copy);
    for (size_t i = 1; i <= len; i++) {
        if (copy[i] == '/' || copy[i] == '\0') {
            char saved = copy[i];
            copy[i] = '\0';
            if (copy[0] != '\0') {
                if (mkdir(copy, 0755) != 0 && errno != EEXIST) {
                    free(copy);
                    return -1;
                }
            }
            copy[i] = saved;
        }
    }
    free(copy);
    return 0;
}

int nya_load_env_file(const char *path) {
    char *raw = NULL;
    size_t len = 0;
    if (nya_load_file(path, &raw, &len) != 0) return -1;
    char *p = raw;
    while (*p) {
        char *nl = strchr(p, '\n');
        if (nl) *nl = '\0';
        size_t l = strlen(p);
        if (l > 0 && p[l - 1] == '\r') p[--l] = '\0';
        while (*p && (*p == ' ' || *p == '\t')) p++;
        if (strncmp(p, "export ", 7) == 0) {
            p += 7;
            while (*p && (*p == ' ' || *p == '\t')) p++;
        }
        if (*p && *p != '#') {
            char *eq = strchr(p, '=');
            if (eq && eq != p) {
                *eq = '\0';
                char *key = p;
                char *kend = eq - 1;
                while (kend >= key && (*kend == ' ' || *kend == '\t')) *kend-- = '\0';
                char *val = eq + 1;
                while (*val && (*val == ' ' || *val == '\t')) val++;
                size_t vlen = strlen(val);
                while (vlen > 0 && (val[vlen - 1] == ' ' || val[vlen - 1] == '\t')) {
                    val[--vlen] = '\0';
                }
                if (vlen >= 2 && ((val[0] == '"' && val[vlen - 1] == '"') ||
                                  (val[0] == '\'' && val[vlen - 1] == '\''))) {
                    val[vlen - 1] = '\0';
                    val++;
                }
                if (*key) setenv(key, val, 0);
            }
        }
        if (!nl) break;
        p = nl + 1;
    }
    free(raw);
    return 0;
}

void nya_now_iso(char *out, size_t cap) {
    if (!out || cap == 0) return;
    time_t t = time(NULL);
    struct tm tm_buf;
    localtime_r(&t, &tm_buf);
    strftime(out, cap, "%Y-%m-%dT%H:%M:%S", &tm_buf);
}

void nya_now_stamp(char *out, size_t cap) {
    if (!out || cap == 0) return;
    time_t t = time(NULL);
    struct tm tm_buf;
    localtime_r(&t, &tm_buf);
    strftime(out, cap, "%Y%m%d-%H%M%S", &tm_buf);
}

int64_t nya_now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + (int64_t)(ts.tv_nsec / 1000000);
}

const char *nya_guess_image_mime(const char *path) {
    if (!path) return NULL;
    const char *dot = strrchr(path, '.');
    if (!dot) return NULL;
    if (nya_strcasecmp(dot, ".png") == 0) return "image/png";
    if (nya_strcasecmp(dot, ".jpg") == 0 || nya_strcasecmp(dot, ".jpeg") == 0) return "image/jpeg";
    if (nya_strcasecmp(dot, ".webp") == 0) return "image/webp";
    if (nya_strcasecmp(dot, ".gif") == 0) return "image/gif";
    return NULL;
}
