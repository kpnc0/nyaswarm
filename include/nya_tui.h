#ifndef NYA_TUI_H
#define NYA_TUI_H

#include "nya_config.h"
#include "nya_provider.h"
#include "nya_store.h"
#include "nya_tools.h"

typedef struct {
    nya_session *session;
    nya_ecosystem *eco;
    const char *base_dir;
    char provider_id[64];
    char model[128];
    int stream;
    int tools_enabled;
    int reasoning_enabled;
    int show_reasoning;
    int auto_approve;
    int no_color;
    int system_overridden;
    char attached_image[512];
} nya_app_state;

int nya_tui_run(nya_app_state *app);

#endif
