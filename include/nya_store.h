#ifndef NYA_STORE_H
#define NYA_STORE_H

#include "nya_buf.h"
#include <stddef.h>
#include <stdint.h>

typedef enum {
    NYA_ROLE_SYSTEM = 0,
    NYA_ROLE_USER,
    NYA_ROLE_ASSISTANT,
    NYA_ROLE_TOOL
} nya_role;

typedef struct {
    int id;
    char timestamp[32];
    nya_role role;
    char *provider;
    char *model;
    char *content;
    char *reasoning;
    char *reasoning_raw_json;
    char *image_path;
    char *image_mime;
    char *tool_calls_json;
    char *tool_call_id;
    char *tool_name;
    int prompt_tokens;
    int completion_tokens;
    int64_t latency_ms;
} nya_msg;

typedef struct {
    char session_id[64];
    char dir_path[512];
    char jsonl_path[1024];
    char md_path[1024];
    char active_provider[32];
    char active_model[128];
    char *system_prompt;
    nya_msg *msgs;
    size_t msg_count;
    size_t msg_cap;
    size_t file_bytes;
} nya_session;

typedef struct {
    char session_id[64];
    char jsonl_path[1024];
    char last_provider[32];
    char last_model[128];
    char updated_at[32];
    char preview[96];
    size_t msg_count;
    size_t file_bytes;
} nya_session_info;

const char *nya_role_str(nya_role r);
nya_role nya_role_from_str(const char *s);

void nya_msg_free_fields(nya_msg *m);
void nya_session_init(nya_session *s, const char *base_dir);
void nya_session_free(nya_session *s);

int nya_session_new(nya_session *s, const char *base_dir, const char *session_id,
                    const char *provider, const char *model, const char *system_prompt);
int nya_session_load(nya_session *s, const char *base_dir, const char *id_or_path);

int nya_session_add_msg(nya_session *s, const nya_msg *msg);
int nya_session_record_switch(nya_session *s, const char *new_provider, const char *new_model);
int nya_session_set_system_prompt(nya_session *s, const char *system_prompt);
int nya_session_rewind(nya_session *s, size_t keep_count);
int nya_session_fork(const nya_session *src, nya_session *dst, const char *new_id);
int nya_session_export_md(const nya_session *s, const char *out_path);

int nya_session_list(const char *base_dir, nya_session_info **out_list, size_t *out_count);
void nya_session_list_free(nya_session_info *list);

#endif
