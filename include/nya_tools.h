#ifndef NYA_TOOLS_H
#define NYA_TOOLS_H

#include "nya_provider.h"
#include "nya_store.h"
#include <stddef.h>

typedef struct {
    char *id;
    char *name;
    char *arguments_json;
} nya_tool_call;

typedef int (*nya_tool_confirm_cb)(const char *tool_name, const char *summary, void *userdata);
typedef void (*nya_tool_event_cb)(const char *event_kind, const char *tool_name,
                                  const char *detail, void *userdata);

const char *nya_tools_schema_json(void);
int nya_tool_is_mutative(const char *tool_name);

int nya_tools_parse_calls(const char *tool_calls_json, nya_tool_call **out_calls,
                          size_t *out_count);
void nya_tools_free_calls(nya_tool_call *calls, size_t count);

int nya_tools_execute(const nya_tool_call *call, int auto_approve,
                      nya_tool_confirm_cb confirm_cb, void *userdata,
                      char **out_text, int *out_denied);

int nya_agent_run_turn(const nya_ecosystem *eco, nya_session *session,
                       const char *provider_id, const char *model_id,
                       const nya_chat_opts *base_opts, int auto_approve,
                       nya_tool_confirm_cb confirm_cb, nya_tool_event_cb event_cb,
                       char *err_buf, size_t err_cap);

#endif
