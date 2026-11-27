#ifndef NYA_CONFIG_H
#define NYA_CONFIG_H

#include "nya_buf.h"
#include <stddef.h>
#include <stdint.h>

#define NYA_MAX_EXTRA_HEADERS 8

typedef struct {
    char id[64];
    char name[128];
    char chat_url[512];
    char models_url[512];
    char env_key[64];
    char auth_header[64];
    char auth_prefix[32];
    char reasoning_mode[32];   /* "none" | "openrouter_object" | "reasoning_effort" */
    char reasoning_effort[32]; /* e.g. "high" */
    int preserve_reasoning_details;
    int default_stream;
    int default_tools;
    int default_reasoning;
    double default_temperature; /* < 0 means omit */
    double default_top_p;       /* < 0 means omit */
    int default_max_tokens;     /* <= 0 means omit */
    char *extra_header_keys[NYA_MAX_EXTRA_HEADERS];
    char *extra_header_vals[NYA_MAX_EXTRA_HEADERS];
    size_t extra_header_count;
    char source_file[512];
} nya_provider_cfg;

typedef struct {
    char provider_id[64];
    char id[128];
    char name[128];
    char alias[64];
    char chat_url[512];        /* optional per-model endpoint override */
    char api_type[32];         /* "chat" (default) | "embeddings" */
    int stream;
    int tools;
    int reasoning;
    int vision;
    char reasoning_mode[32];
    char reasoning_effort[32];
    int preserve_reasoning_details;
    double temperature;        /* < 0 means omit */
    double top_p;              /* < 0 means omit */
    int max_tokens;            /* <= 0 means omit */
    char *extra_body_json;     /* optional JSON object string merged into payload */
    char source_file[512];
    int from_live_api;
} nya_model_cfg;

typedef struct {
    char provider_id[64];
    char api_key_raw[256];
    char header_override[64];
    char prefix_override[32];
} nya_api_entry;

typedef struct {
    char base_dir[512];
    char instructions_path[1024];
    char *default_instructions;
    nya_provider_cfg *providers;
    size_t provider_count;
    size_t provider_cap;
    nya_model_cfg *models;
    size_t model_count;
    size_t model_cap;
    nya_api_entry *api_keys;
    size_t api_count;
    size_t api_cap;
    uint64_t config_sig;
} nya_ecosystem;

void nya_default_base_dir(char *out, size_t cap);

void nya_ecosystem_init(nya_ecosystem *eco, const char *base_dir);
void nya_ecosystem_free(nya_ecosystem *eco);

int nya_ecosystem_ensure_defaults(const char *base_dir);
int nya_ecosystem_write_defaults(const char *base_dir, int overwrite_models_and_manual);
int nya_ecosystem_load(nya_ecosystem *eco, const char *base_dir);
int nya_ecosystem_reload_if_changed(nya_ecosystem *eco, int *reloaded_out);

const nya_provider_cfg *nya_ecosystem_find_provider(const nya_ecosystem *eco, const char *id);
const nya_model_cfg *nya_ecosystem_find_model(const nya_ecosystem *eco, const char *query,
                                              const char *hint_provider);
const char *nya_ecosystem_resolve_api_key(const nya_ecosystem *eco, const char *provider_id,
                                          const char **out_header, const char **out_prefix);
int nya_ecosystem_provider_has_auth(const nya_ecosystem *eco, const char *provider_id);

int nya_ecosystem_upsert_live_model(nya_ecosystem *eco, const nya_model_cfg *m);
int nya_ecosystem_save_model(nya_ecosystem *eco, const nya_model_cfg *m, const char *target_file);
int nya_ecosystem_save_provider(nya_ecosystem *eco, const nya_provider_cfg *p);
int nya_ecosystem_set_api_key(nya_ecosystem *eco, const char *provider_id, const char *key_or_env);

#endif
