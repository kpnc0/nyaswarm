#ifndef NYA_PROVIDER_H
#define NYA_PROVIDER_H

#include "nya_buf.h"
#include "nya_config.h"
#include "nya_store.h"
#include <stddef.h>
#include <stdint.h>

typedef enum {
    NYA_DELTA_CONTENT = 0,
    NYA_DELTA_REASONING,
    NYA_DELTA_STATUS
} nya_delta_kind;

typedef void (*nya_delta_cb)(nya_delta_kind kind, const char *text, void *userdata);
typedef int (*nya_cancel_cb)(void *userdata);

typedef struct {
    char *content;
    char *reasoning;
    char *reasoning_raw_json;
    char *tool_calls_json;
    int prompt_tokens;
    int completion_tokens;
    int64_t latency_ms;
    int http_status;
    int cancelled;
    char error[512];
} nya_chat_response;

typedef struct {
    int stream;
    int reasoning;
    int tools_enabled;
    double temperature;
    int max_tokens;
    const char *tools_schema_json;
    nya_delta_cb on_delta;
    nya_cancel_cb on_cancel_poll;
    void *userdata;
} nya_chat_opts;

int nya_catalog_refresh_provider(nya_ecosystem *eco, const char *provider_id,
                                 char *err, size_t err_cap);

void nya_chat_response_free(nya_chat_response *r);
int nya_provider_chat(const nya_ecosystem *eco, const char *provider_id, const char *model_id,
                      const nya_session *session, const nya_chat_opts *opts,
                      nya_chat_response *out);

/* Low-level HTTP transport (csrc/nya_http.c) */
typedef int (*nya_http_line_cb)(const char *line, size_t len, void *userdata);

typedef struct {
    int http_status;
    int cancelled;
    char error[512];
    nya_buf body;
} nya_http_result;

int nya_http_request(const char *method, const char *url,
                     const char *auth_header, const char *auth_value,
                     const nya_provider_cfg *extra_prov,
                     const char *accept_hdr, const char *req_body, size_t req_len,
                     nya_http_line_cb on_line, void *line_userdata,
                     nya_cancel_cb on_cancel, void *cancel_userdata,
                     nya_http_result *res);
void nya_http_result_free(nya_http_result *res);

#endif
