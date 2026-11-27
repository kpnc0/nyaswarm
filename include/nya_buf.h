#ifndef NYA_BUF_H
#define NYA_BUF_H

#include <stddef.h>
#include <stdint.h>

/**
 * Dynamic growable byte buffer with NUL-terminated invariant when non-NULL.
 */
typedef struct {
    char *data;
    size_t len;
    size_t cap;
} nya_buf;

void nya_buf_init(nya_buf *b);
void nya_buf_free(nya_buf *b);
void nya_buf_clear(nya_buf *b);
int nya_buf_reserve(nya_buf *b, size_t extra);
int nya_buf_append(nya_buf *b, const void *src, size_t n);
int nya_buf_append_str(nya_buf *b, const char *s);
int nya_buf_append_char(nya_buf *b, char c);
int nya_buf_appendf(nya_buf *b, const char *fmt, ...);
int nya_buf_append_json_str(nya_buf *b, const char *s);
int nya_buf_append_base64(nya_buf *b, const uint8_t *bytes, size_t len);
char *nya_buf_detach(nya_buf *b, size_t *out_len);

char *nya_strdup(const char *s);
char *nya_strndup(const char *s, size_t n);
int nya_strcasecmp(const char *a, const char *b);
const char *nya_strcasestr(const char *haystack, const char *needle);

int nya_load_file(const char *path, char **out_data, size_t *out_len);
int nya_write_file_atomic(const char *path, const void *data, size_t len);
int nya_ensure_dir(const char *path);
int nya_load_env_file(const char *path);

void nya_now_iso(char *out, size_t cap);
void nya_now_stamp(char *out, size_t cap);
int64_t nya_now_ms(void);
const char *nya_guess_image_mime(const char *path);

#endif
