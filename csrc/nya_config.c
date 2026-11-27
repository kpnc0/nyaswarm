#define _POSIX_C_SOURCE 200809L
#include "nya_config.h"
#include "nya_json.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

void nya_default_base_dir(char *out, size_t cap) {
    if (!out || cap == 0) return;
    const char *override = getenv("NYASWARM_HOME");
    if (override && override[0]) {
        snprintf(out, cap, "%s", override);
        return;
    }
    const char *home = getenv("HOME");
    if (home && home[0]) {
        snprintf(out, cap, "%s/.nyaswarm", home);
        return;
    }
    snprintf(out, cap, ".nyaswarm");
}

static void provider_cfg_free_fields(nya_provider_cfg *p) {
    for (size_t i = 0; i < p->extra_header_count; i++) {
        free(p->extra_header_keys[i]);
        free(p->extra_header_vals[i]);
    }
    memset(p, 0, sizeof(*p));
}

static void model_cfg_free_fields(nya_model_cfg *m) {
    free(m->extra_body_json);
    memset(m, 0, sizeof(*m));
}

void nya_ecosystem_init(nya_ecosystem *eco, const char *base_dir) {
    memset(eco, 0, sizeof(*eco));
    if (base_dir && base_dir[0]) {
        snprintf(eco->base_dir, sizeof(eco->base_dir), "%s", base_dir);
    } else {
        nya_default_base_dir(eco->base_dir, sizeof(eco->base_dir));
    }
}

void nya_ecosystem_free(nya_ecosystem *eco) {
    if (!eco) return;
    free(eco->default_instructions);
    for (size_t i = 0; i < eco->provider_count; i++) {
        provider_cfg_free_fields(&eco->providers[i]);
    }
    free(eco->providers);
    for (size_t i = 0; i < eco->model_count; i++) {
        model_cfg_free_fields(&eco->models[i]);
    }
    free(eco->models);
    free(eco->api_keys);
    memset(eco, 0, sizeof(*eco));
}

static int dir_has_json(const char *dir_path) {
    DIR *d = opendir(dir_path);
    if (!d) return 0;
    struct dirent *ent;
    int found = 0;
    while ((ent = readdir(d)) != NULL) {
        size_t n = strlen(ent->d_name);
        if (n > 5 && strcmp(ent->d_name + n - 5, ".json") == 0) {
            found = 1;
            break;
        }
    }
    closedir(d);
    return found;
}

static const char MANUAL_STE100[] =
    "# nyaswarm Configuration Manual (ASD-STE100)\n\n"
    "## 1. Purpose and Scope\n\n"
    "This manual tells you how to add a custom provider and a custom model to nyaswarm.\n"
    "The binary sends JSON payloads over HTTPS to a provider endpoint.\n"
    "The binary receives JSON or Server-Sent Events (SSE) responses from that endpoint.\n"
    "The binary stores conversation data in transparent JSONL session files.\n"
    "Future releases will expand file read/write, shell command, and Python execution tools after proof of concept.\n\n"
    "## 2. Folder Structure\n\n"
    "nyaswarm stores all configuration files in `~/.nyaswarm`:\n\n"
    "- `~/.nyaswarm/api.json`: Stores API tokens for each provider ID.\n"
    "- `~/.nyaswarm/providers/*.json`: Defines provider endpoints and request defaults.\n"
    "- `~/.nyaswarm/models/*.json`: Defines models as subsets of a provider ID.\n"
    "- `~/.nyaswarm/instructions/instructions.md`: Stores the default system instructions.\n"
    "- `~/.nyaswarm/sessions/*.jsonl`: Stores the conversation history.\n\n"
    "The binary monitors these configuration files for changes.\n"
    "When you save a file, the binary reloads the configuration automatically.\n\n"
    "## 3. Add a Provider Token in `api.json`\n\n"
    "The binary locks models for a provider when no token is present.\n"
    "Locked models appear in grey in the model selector.\n\n"
    "1. Open `~/.nyaswarm/api.json`.\n"
    "2. Add a key-value pair with the provider ID as the key.\n"
    "3. Set the value to a literal token string or an environment variable reference (`\"$ENV_NAME\"`).\n"
    "4. Save the file.\n\n"
    "Example:\n\n"
    "```json\n"
    "{\n"
    "  \"openrouter\": \"sk-or-v1-...\",\n"
    "  \"groq\": \"$GROQ_API_KEY\",\n"
    "  \"my_provider\": \"token-value\"\n"
    "}\n"
    "```\n\n"
    "For a local endpoint that does not use authentication, set `\"env_key\": \"\"` in the provider file and `\"my_provider\": \"\"` in `api.json`.\n\n"
    "## 4. Add a Custom Provider File\n\n"
    "1. Create a file named `~/.nyaswarm/providers/<provider_id>.json`.\n"
    "2. Add a JSON object with the parameters from Table 1.\n"
    "3. Save the file.\n\n"
    "### Table 1: Provider Parameters\n\n"
    "| Parameter | Type | Default | Description |\n"
    "|---|---|---|---|\n"
    "| `id` | string | required | Unique provider identifier (example: `my_provider`). |\n"
    "| `name` | string | `id` | Display name in the user interface. |\n"
    "| `chat_url` | string | required | Full HTTPS URL for chat completions. |\n"
    "| `models_url` | string | `\"\"` | Optional URL for `GET /models` catalog refresh. |\n"
    "| `env_key` | string | `\"\"` | Fallback environment variable name if `api.json` has no entry. |\n"
    "| `auth_header` | string | `\"Authorization\"` | HTTP header name for the API token. |\n"
    "| `auth_prefix` | string | `\"Bearer \"` | Prefix placed before the token value. |\n"
    "| `reasoning_mode` | string | `\"none\"` | Set to `\"none\"`, `\"openrouter_object\"`, or `\"reasoning_effort\"`. |\n"
    "| `reasoning_effort` | string | `\"high\"` | Effort value sent when `reasoning_mode` is `\"reasoning_effort\"`. |\n"
    "| `preserve_reasoning_details` | boolean | `false` | Set to `true` to keep `reasoning_details` across turns. |\n"
    "| `stream` | boolean | `true` | Default streaming setting for models under this provider. |\n"
    "| `tools` | boolean | `true` | Default tool-calling setting for models under this provider. |\n"
    "| `reasoning` | boolean | `true` | Default reasoning setting for models under this provider. |\n"
    "| `temperature` | number | omitted | Default sampling temperature (omit or negative to skip). |\n"
    "| `top_p` | number | omitted | Default nucleus sampling value. |\n"
    "| `max_tokens` | integer | `4096` | Default maximum output tokens. |\n"
    "| `extra_headers` | object | `{}` | Optional map of extra HTTP header strings. |\n\n"
    "Example provider file (`~/.nyaswarm/providers/custom_ai.json`):\n\n"
    "```json\n"
    "{\n"
    "  \"id\": \"custom_ai\",\n"
    "  \"name\": \"Custom AI\",\n"
    "  \"chat_url\": \"https://api.example.com/v1/chat/completions\",\n"
    "  \"env_key\": \"CUSTOM_AI_KEY\",\n"
    "  \"auth_header\": \"Authorization\",\n"
    "  \"auth_prefix\": \"Bearer \",\n"
    "  \"reasoning_mode\": \"none\",\n"
    "  \"stream\": true,\n"
    "  \"tools\": false\n"
    "}\n"
    "```\n\n"
    "## 5. Add a Custom Model File\n\n"
    "Each model inherits defaults from its provider file and overrides incompatible flags.\n\n"
    "1. Create or open `~/.nyaswarm/models/<provider_id>.json`.\n"
    "2. Set `\"provider\"` to the matching provider ID.\n"
    "3. Add model objects inside the `\"models\"` array using Table 2.\n"
    "4. Save the file.\n\n"
    "### Table 2: Model Parameters\n\n"
    "| Parameter | Type | Description |\n"
    "|---|---|---|\n"
    "| `id` | string | Required model identifier sent in the JSON `\"model\"` field. |\n"
    "| `name` | string | Optional display name. |\n"
    "| `alias` | string | Optional short name for `/model <alias>` or `--model <alias>`. |\n"
    "| `chat_url` | string | Optional endpoint URL override for this model only. |\n"
    "| `api_type` | string | Set to `\"chat\"` (default) or `\"embeddings\"`. |\n"
    "| `stream` | boolean | Set to `false` if the endpoint rejects `\"stream\": true`. |\n"
    "| `tools` | boolean | Set to `false` if the endpoint rejects `\"tools\"` schemas. |\n"
    "| `reasoning` | boolean | Set to `false` to omit reasoning fields. |\n"
    "| `vision` | boolean | Set to `true` if the model accepts `image_url` data. |\n"
    "| `reasoning_mode` | string | Overrides the provider `reasoning_mode`. |\n"
    "| `reasoning_effort` | string | Overrides the provider `reasoning_effort`. |\n"
    "| `temperature` | number | Overrides sampling temperature. |\n"
    "| `top_p` | number | Overrides `top_p`. |\n"
    "| `max_tokens` | integer | Overrides `max_tokens`. |\n"
    "| `extra_body` | object | Key-value pairs merged directly into the top-level JSON payload. |\n\n"
    "Example model file (`~/.nyaswarm/models/custom_ai.json`):\n\n"
    "```json\n"
    "{\n"
    "  \"provider\": \"custom_ai\",\n"
    "  \"models\": [\n"
    "    {\n"
    "      \"id\": \"custom-chat-v1\",\n"
    "      \"alias\": \"cchat\",\n"
    "      \"stream\": false,\n"
    "      \"tools\": false,\n"
    "      \"reasoning\": false,\n"
    "      \"temperature\": 0.5,\n"
    "      \"max_tokens\": 1024,\n"
    "      \"extra_body\": {\n"
    "        \"seed\": 0\n"
    "      }\n"
    "    }\n"
    "  ]\n"
    "}\n"
    "```\n\n"
    "## 6. Interactive Commands\n\n"
    "- Run `/model` or press `Ctrl+O` to open the model selector.\n"
    "- Press `Ctrl+A` in the model selector to open the Add Model form.\n"
    "- Press `Ctrl+S` or `Ctrl+T` on a model row to toggle `stream` or `tools`.\n"
    "- Run `/set-key <provider> <token>` to save a token to `~/.nyaswarm/api.json`.\n"
    "- Run `/config` to inspect loaded providers, token status, and model flags.\n";

int nya_ecosystem_write_defaults(const char *base_dir, int overwrite_models_and_manual) {
    char def_dir[512];
    if (!base_dir || !base_dir[0]) {
        nya_default_base_dir(def_dir, sizeof(def_dir));
        base_dir = def_dir;
    }
    char prov_dir[768], mod_dir[768], sess_dir[768], inst_dir[768], path[1024];
    snprintf(prov_dir, sizeof(prov_dir), "%s/providers", base_dir);
    snprintf(mod_dir, sizeof(mod_dir), "%s/models", base_dir);
    snprintf(sess_dir, sizeof(sess_dir), "%s/sessions", base_dir);
    snprintf(inst_dir, sizeof(inst_dir), "%s/instructions", base_dir);

    if (nya_ensure_dir(base_dir) != 0 || nya_ensure_dir(prov_dir) != 0 ||
        nya_ensure_dir(mod_dir) != 0 || nya_ensure_dir(sess_dir) != 0 ||
        nya_ensure_dir(inst_dir) != 0) {
        return -1;
    }

    struct stat st;
    snprintf(path, sizeof(path), "%s/instructions.md", inst_dir);
    if (stat(path, &st) != 0) {
        const char *inst_default =
            "You are nyaswarm, a helpful, concise AI assistant running inside a lightweight C "
            "agentic harness.\n"
            "When tools are enabled, inspect files accurately before answering.\n";
        nya_write_file_atomic(path, inst_default, strlen(inst_default));
    }

    snprintf(path, sizeof(path), "%s/MANUAL.md", base_dir);
    if (overwrite_models_and_manual || stat(path, &st) != 0) {
        nya_write_file_atomic(path, MANUAL_STE100, strlen(MANUAL_STE100));
    }

    snprintf(path, sizeof(path), "%s/api.json", base_dir);
    if (stat(path, &st) != 0) {
        const char *api_default =
            "{\n"
            "  \"openrouter\": \"$OPENROUTER_API_KEY\",\n"
            "  \"groq\": \"$GROQ_API_KEY\",\n"
            "  \"nvidia\": \"$NVIDIA_API_KEY\"\n"
            "}\n";
        nya_write_file_atomic(path, api_default, strlen(api_default));
    }

    if (overwrite_models_and_manual || !dir_has_json(prov_dir)) {
        const char *p_or =
            "{\n"
            "  \"id\": \"openrouter\",\n"
            "  \"name\": \"OpenRouter\",\n"
            "  \"chat_url\": \"https://openrouter.ai/api/v1/chat/completions\",\n"
            "  \"models_url\": \"https://openrouter.ai/api/v1/models\",\n"
            "  \"env_key\": \"OPENROUTER_API_KEY\",\n"
            "  \"auth_header\": \"Authorization\",\n"
            "  \"auth_prefix\": \"Bearer \",\n"
            "  \"reasoning_mode\": \"openrouter_object\",\n"
            "  \"preserve_reasoning_details\": true,\n"
            "  \"stream\": true,\n"
            "  \"tools\": true,\n"
            "  \"reasoning\": true,\n"
            "  \"extra_headers\": {\n"
            "    \"X-Title\": \"nyaswarm\"\n"
            "  }\n"
            "}\n";
        snprintf(path, sizeof(path), "%s/openrouter.json", prov_dir);
        nya_write_file_atomic(path, p_or, strlen(p_or));

        const char *p_groq =
            "{\n"
            "  \"id\": \"groq\",\n"
            "  \"name\": \"Groq\",\n"
            "  \"chat_url\": \"https://api.groq.com/openai/v1/chat/completions\",\n"
            "  \"models_url\": \"https://api.groq.com/openai/v1/models\",\n"
            "  \"env_key\": \"GROQ_API_KEY\",\n"
            "  \"auth_header\": \"Authorization\",\n"
            "  \"auth_prefix\": \"Bearer \",\n"
            "  \"reasoning_mode\": \"none\",\n"
            "  \"preserve_reasoning_details\": false,\n"
            "  \"stream\": true,\n"
            "  \"tools\": true,\n"
            "  \"reasoning\": true\n"
            "}\n";
        snprintf(path, sizeof(path), "%s/groq.json", prov_dir);
        nya_write_file_atomic(path, p_groq, strlen(p_groq));

        const char *p_nv =
            "{\n"
            "  \"id\": \"nvidia\",\n"
            "  \"name\": \"NVIDIA NIM\",\n"
            "  \"chat_url\": \"https://integrate.api.nvidia.com/v1/chat/completions\",\n"
            "  \"models_url\": \"https://integrate.api.nvidia.com/v1/models\",\n"
            "  \"env_key\": \"NVIDIA_API_KEY\",\n"
            "  \"auth_header\": \"Authorization\",\n"
            "  \"auth_prefix\": \"Bearer \",\n"
            "  \"reasoning_mode\": \"reasoning_effort\",\n"
            "  \"reasoning_effort\": \"high\",\n"
            "  \"preserve_reasoning_details\": false,\n"
            "  \"stream\": true,\n"
            "  \"tools\": true,\n"
            "  \"reasoning\": true,\n"
            "  \"temperature\": 0.5,\n"
            "  \"top_p\": 1.0,\n"
            "  \"max_tokens\": 4096\n"
            "}\n";
        snprintf(path, sizeof(path), "%s/nvidia.json", prov_dir);
        nya_write_file_atomic(path, p_nv, strlen(p_nv));
    }

    if (overwrite_models_and_manual || !dir_has_json(mod_dir)) {
        const char *m_or =
            "{\n"
            "  \"provider\": \"openrouter\",\n"
            "  \"models\": [\n"
            "    {\n"
            "      \"id\": \"deepseek/deepseek-v4.1-flash-1017\",\n"
            "      \"name\": \"DeepSeek V4.1 Flash\",\n"
            "      \"alias\": \"deepseek\",\n"
            "      \"stream\": true,\n"
            "      \"tools\": true,\n"
            "      \"reasoning\": true,\n"
            "      \"vision\": false\n"
            "    },\n"
            "    {\n"
            "      \"id\": \"openai/gpt-6.2-astra-pro\",\n"
            "      \"name\": \"GPT 6.2 Astra Pro\",\n"
            "      \"alias\": \"astra\",\n"
            "      \"stream\": true,\n"
            "      \"tools\": true,\n"
            "      \"reasoning\": false,\n"
            "      \"vision\": false\n"
            "    },\n"
            "    {\n"
            "      \"id\": \"xiaomi/mimo-v2.6-flash-mopd\",\n"
            "      \"name\": \"MiMo V2.6 Flash MOPD\",\n"
            "      \"alias\": \"mimo\",\n"
            "      \"stream\": true,\n"
            "      \"tools\": true,\n"
            "      \"reasoning\": false,\n"
            "      \"vision\": false\n"
            "    }\n"
            "  ]\n"
            "}\n";
        snprintf(path, sizeof(path), "%s/openrouter.json", mod_dir);
        nya_write_file_atomic(path, m_or, strlen(m_or));

        const char *m_groq =
            "{\n"
            "  \"provider\": \"groq\",\n"
            "  \"models\": [\n"
            "    {\n"
            "      \"id\": \"qwen/qwen3.8-27b\",\n"
            "      \"name\": \"Qwen 3.8 27B\",\n"
            "      \"alias\": \"qwen\",\n"
            "      \"stream\": true,\n"
            "      \"tools\": true,\n"
            "      \"reasoning\": true,\n"
            "      \"vision\": true,\n"
            "      \"max_tokens\": 16384\n"
            "    },\n"
            "    {\n"
            "      \"id\": \"openai/gpt-oss-120b\",\n"
            "      \"name\": \"GPT OSS 120B\",\n"
            "      \"alias\": \"oss-120b\",\n"
            "      \"stream\": true,\n"
            "      \"tools\": true,\n"
            "      \"reasoning\": true,\n"
            "      \"vision\": false\n"
            "    },\n"
            "    {\n"
            "      \"id\": \"openai/gpt-oss-20b\",\n"
            "      \"name\": \"GPT OSS 20B\",\n"
            "      \"alias\": \"oss-20b\",\n"
            "      \"stream\": true,\n"
            "      \"tools\": true,\n"
            "      \"reasoning\": true,\n"
            "      \"vision\": false\n"
            "    },\n"
            "    {\n"
            "      \"id\": \"openai/gpt-oss-safeguard-20b\",\n"
            "      \"name\": \"Safety GPT OSS 20B\",\n"
            "      \"alias\": \"safeguard-20b\",\n"
            "      \"stream\": true,\n"
            "      \"tools\": true,\n"
            "      \"reasoning\": true,\n"
            "      \"vision\": false\n"
            "    },\n"
            "    {\n"
            "      \"id\": \"allam-2-7b\",\n"
            "      \"name\": \"ALLaM-2-7b\",\n"
            "      \"alias\": \"allam\",\n"
            "      \"stream\": true,\n"
            "      \"tools\": false,\n"
            "      \"reasoning\": false,\n"
            "      \"vision\": false,\n"
            "      \"max_tokens\": 4096\n"
            "    },\n"
            "    {\n"
            "      \"id\": \"meta-llama/llama-prompt-guard-2-86m\",\n"
            "      \"name\": \"Prompt Guard 2 86M\",\n"
            "      \"alias\": \"guard-86m\",\n"
            "      \"stream\": true,\n"
            "      \"tools\": false,\n"
            "      \"reasoning\": false,\n"
            "      \"vision\": false,\n"
            "      \"max_tokens\": 512\n"
            "    },\n"
            "    {\n"
            "      \"id\": \"meta-llama/llama-prompt-guard-2-22m\",\n"
            "      \"name\": \"Llama Prompt Guard 2 22M\",\n"
            "      \"alias\": \"guard-22m\",\n"
            "      \"stream\": true,\n"
            "      \"tools\": false,\n"
            "      \"reasoning\": false,\n"
            "      \"vision\": false,\n"
            "      \"max_tokens\": 512\n"
            "    }\n"
            "  ]\n"
            "}\n";
        snprintf(path, sizeof(path), "%s/groq.json", mod_dir);
        nya_write_file_atomic(path, m_groq, strlen(m_groq));

        const char *m_nv =
            "{\n"
            "  \"provider\": \"nvidia\",\n"
            "  \"models\": [\n"
            "    {\n"
            "      \"id\": \"mistralai/mistral-large-4-1t-a52b\",\n"
            "      \"name\": \"Mistral Large 4 1T\",\n"
            "      \"alias\": \"mistral\",\n"
            "      \"stream\": true,\n"
            "      \"tools\": true,\n"
            "      \"reasoning\": true,\n"
            "      \"reasoning_mode\": \"reasoning_effort\",\n"
            "      \"reasoning_effort\": \"high\",\n"
            "      \"vision\": true,\n"
            "      \"temperature\": 0.5,\n"
            "      \"top_p\": 1.0,\n"
            "      \"max_tokens\": 4096\n"
            "    },\n"
            "    {\n"
            "      \"id\": \"z-ai/glm-5.3-flash\",\n"
            "      \"name\": \"GLM 5.3 Flash\",\n"
            "      \"alias\": \"glm\",\n"
            "      \"stream\": false,\n"
            "      \"tools\": false,\n"
            "      \"reasoning\": false,\n"
            "      \"vision\": false,\n"
            "      \"temperature\": 0.5,\n"
            "      \"top_p\": 1.0,\n"
            "      \"max_tokens\": 1024,\n"
            "      \"extra_body\": {\"frequency_penalty\": 0, \"presence_penalty\": 0, \"seed\": 0}\n"
            "    },\n"
            "    {\n"
            "      \"id\": \"moonshotai/kimi-k3.1-pro\",\n"
            "      \"name\": \"Kimi K3.1 Pro\",\n"
            "      \"alias\": \"kimi\",\n"
            "      \"stream\": true,\n"
            "      \"tools\": true,\n"
            "      \"reasoning\": true,\n"
            "      \"reasoning_mode\": \"reasoning_effort\",\n"
            "      \"reasoning_effort\": \"low\",\n"
            "      \"vision\": true,\n"
            "      \"max_tokens\": 16384,\n"
            "      \"extra_body\": {\"seed\": 0}\n"
            "    },\n"
            "    {\n"
            "      \"id\": \"poolside/laguna-xs-2.1\",\n"
            "      \"name\": \"Laguna XS 2.1\",\n"
            "      \"alias\": \"laguna\",\n"
            "      \"stream\": true,\n"
            "      \"tools\": false,\n"
            "      \"reasoning\": false,\n"
            "      \"vision\": false,\n"
            "      \"temperature\": 1.0,\n"
            "      \"top_p\": 0.95,\n"
            "      \"max_tokens\": 8192\n"
            "    },\n"
            "    {\n"
            "      \"id\": \"minimaxai/minimax-m3.1-flash\",\n"
            "      \"name\": \"MiniMax M3.1 Flash\",\n"
            "      \"alias\": \"minimax\",\n"
            "      \"stream\": true,\n"
            "      \"tools\": false,\n"
            "      \"reasoning\": false,\n"
            "      \"vision\": true,\n"
            "      \"temperature\": 1.0,\n"
            "      \"top_p\": 0.95,\n"
            "      \"max_tokens\": 16384,\n"
            "      \"extra_body\": {\"seed\": 0}\n"
            "    },\n"
            "    {\n"
            "      \"id\": \"nvidia/nemotron-3.5-embed-1b\",\n"
            "      \"name\": \"Nemotron 3.5 Embed 1B\",\n"
            "      \"alias\": \"nemotron-embed\",\n"
            "      \"chat_url\": \"https://integrate.api.nvidia.com/v1/embeddings\",\n"
            "      \"api_type\": \"embeddings\",\n"
            "      \"stream\": false,\n"
            "      \"tools\": false,\n"
            "      \"reasoning\": false,\n"
            "      \"vision\": true,\n"
            "      \"extra_body\": {\"modality\": \"text_image\", \"input_type\": \"passage\", \"encoding_format\": \"float\", \"truncate\": \"END\"}\n"
            "    }\n"
            "  ]\n"
            "}\n";
        snprintf(path, sizeof(path), "%s/nvidia.json", mod_dir);
        nya_write_file_atomic(path, m_nv, strlen(m_nv));
    }
    return 0;
}

int nya_ecosystem_ensure_defaults(const char *base_dir) {
    return nya_ecosystem_write_defaults(base_dir, 0);
}

static int cmp_str_asc(const void *a, const void *b) {
    return strcmp(*(const char *const *)a, *(const char *const *)b);
}

static int list_json_files(const char *dir_path, char ***out_paths, size_t *out_count) {
    *out_paths = NULL;
    *out_count = 0;
    DIR *d = opendir(dir_path);
    if (!d) return 0;
    char **arr = NULL;
    size_t count = 0, cap = 0;
    struct dirent *ent;
    while ((ent = readdir(d)) != NULL) {
        size_t n = strlen(ent->d_name);
        if (n <= 5 || strcmp(ent->d_name + n - 5, ".json") != 0) continue;
        if (count == cap) {
            size_t nc = cap ? cap * 2 : 16;
            char **na = realloc(arr, nc * sizeof(char *));
            if (!na) break;
            arr = na;
            cap = nc;
        }
        nya_buf p;
        nya_buf_init(&p);
        nya_buf_appendf(&p, "%s/%s", dir_path, ent->d_name);
        arr[count++] = nya_buf_detach(&p, NULL);
    }
    closedir(d);
    if (count > 1) qsort(arr, count, sizeof(char *), cmp_str_asc);
    *out_paths = arr;
    *out_count = count;
    return 0;
}

static void free_file_list(char **paths, size_t count) {
    for (size_t i = 0; i < count; i++) free(paths[i]);
    free(paths);
}

static uint64_t hash_stat_sig(const char *base_dir) {
    uint64_t h = 1469598103934665603ULL;
    char path[1024];
    struct stat st;
    snprintf(path, sizeof(path), "%s/api.json", base_dir);
    if (stat(path, &st) == 0) {
        h ^= (uint64_t)st.st_mtime ^ ((uint64_t)st.st_size << 16);
        h *= 1099511628211ULL;
    }
    snprintf(path, sizeof(path), "%s/instructions/instructions.md", base_dir);
    if (stat(path, &st) == 0) {
        h ^= (uint64_t)st.st_mtime ^ ((uint64_t)st.st_size << 24);
        h *= 1099511628211ULL;
    }
    const char *subdirs[2] = {"providers", "models"};
    for (int s = 0; s < 2; s++) {
        snprintf(path, sizeof(path), "%s/%s", base_dir, subdirs[s]);
        char **files = NULL;
        size_t n = 0;
        list_json_files(path, &files, &n);
        h ^= (uint64_t)n;
        h *= 1099511628211ULL;
        for (size_t i = 0; i < n; i++) {
            if (stat(files[i], &st) == 0) {
                for (const char *c = files[i]; *c; c++) {
                    h ^= (unsigned char)*c;
                    h *= 1099511628211ULL;
                }
                h ^= (uint64_t)st.st_mtime ^ ((uint64_t)st.st_size << 16);
                h *= 1099511628211ULL;
            }
        }
        free_file_list(files, n);
    }
    return h;
}

static void upsert_provider(nya_ecosystem *eco, const nya_provider_cfg *src) {
    if (!src->id[0]) return;
    for (size_t i = 0; i < eco->provider_count; i++) {
        if (strcmp(eco->providers[i].id, src->id) == 0) {
            provider_cfg_free_fields(&eco->providers[i]);
            eco->providers[i] = *src;
            for (size_t k = 0; k < src->extra_header_count; k++) {
                eco->providers[i].extra_header_keys[k] = nya_strdup(src->extra_header_keys[k]);
                eco->providers[i].extra_header_vals[k] = nya_strdup(src->extra_header_vals[k]);
            }
            return;
        }
    }
    if (eco->provider_count == eco->provider_cap) {
        size_t nc = eco->provider_cap ? eco->provider_cap * 2 : 8;
        nya_provider_cfg *np = realloc(eco->providers, nc * sizeof(nya_provider_cfg));
        if (!np) return;
        eco->providers = np;
        eco->provider_cap = nc;
    }
    nya_provider_cfg *dst = &eco->providers[eco->provider_count++];
    *dst = *src;
    for (size_t k = 0; k < src->extra_header_count; k++) {
        dst->extra_header_keys[k] = nya_strdup(src->extra_header_keys[k]);
        dst->extra_header_vals[k] = nya_strdup(src->extra_header_vals[k]);
    }
}

static void parse_provider_obj(nya_ecosystem *eco, const nya_json_val *obj, const char *src_path) {
    if (!obj || obj->type != NYA_JSON_OBJ) return;
    const char *id = nya_json_get_str(obj, "id");
    if (!id || !id[0]) return;

    nya_provider_cfg p;
    memset(&p, 0, sizeof(p));
    snprintf(p.id, sizeof(p.id), "%.63s", id);
    const char *name = nya_json_get_str(obj, "name");
    snprintf(p.name, sizeof(p.name), "%.127s", (name && name[0]) ? name : id);
    const char *chat_url = nya_json_get_str(obj, "chat_url");
    if (!chat_url) chat_url = nya_json_get_str(obj, "url");
    if (chat_url) snprintf(p.chat_url, sizeof(p.chat_url), "%.511s", chat_url);
    const char *models_url = nya_json_get_str(obj, "models_url");
    if (models_url) snprintf(p.models_url, sizeof(p.models_url), "%.511s", models_url);
    const char *env_key = nya_json_get_str(obj, "env_key");
    if (env_key) snprintf(p.env_key, sizeof(p.env_key), "%.63s", env_key);
    const char *ah = nya_json_get_str(obj, "auth_header");
    snprintf(p.auth_header, sizeof(p.auth_header), "%.63s", (ah && ah[0]) ? ah : "Authorization");
    const char *ap = nya_json_get_str(obj, "auth_prefix");
    snprintf(p.auth_prefix, sizeof(p.auth_prefix), "%.31s", ap ? ap : "Bearer ");
    const char *rm = nya_json_get_str(obj, "reasoning_mode");
    snprintf(p.reasoning_mode, sizeof(p.reasoning_mode), "%.31s", (rm && rm[0]) ? rm : "none");
    const char *re = nya_json_get_str(obj, "reasoning_effort");
    snprintf(p.reasoning_effort, sizeof(p.reasoning_effort), "%.31s", (re && re[0]) ? re : "high");

    p.preserve_reasoning_details = nya_json_get_bool(obj, "preserve_reasoning_details", 0);
    p.default_stream = nya_json_get_bool(obj, "stream", 1);
    p.default_tools = nya_json_get_bool(obj, "tools", 1);
    p.default_reasoning = nya_json_get_bool(obj, "reasoning", 1);
    p.default_temperature = nya_json_get_num(obj, "temperature", -1.0);
    p.default_top_p = nya_json_get_num(obj, "top_p", -1.0);
    p.default_max_tokens = (int)nya_json_get_num(obj, "max_tokens", 4096);
    snprintf(p.source_file, sizeof(p.source_file), "%.511s", src_path);

    const nya_json_val *eh = nya_json_get(obj, "extra_headers");
    if (eh && eh->type == NYA_JSON_OBJ) {
        for (size_t i = 0; i < eh->u.obj.count && p.extra_header_count < NYA_MAX_EXTRA_HEADERS; i++) {
            const nya_json_val *hv = eh->u.obj.entries[i].val;
            if (hv && hv->type == NYA_JSON_STR) {
                p.extra_header_keys[p.extra_header_count] = nya_strdup(eh->u.obj.entries[i].key);
                p.extra_header_vals[p.extra_header_count] = nya_strdup(hv->u.string);
                p.extra_header_count++;
            }
        }
    }

    upsert_provider(eco, &p);
    for (size_t i = 0; i < p.extra_header_count; i++) {
        free(p.extra_header_keys[i]);
        free(p.extra_header_vals[i]);
    }
}

static void upsert_model(nya_ecosystem *eco, const nya_model_cfg *src) {
    if (!src->id[0] || !src->provider_id[0]) return;
    for (size_t i = 0; i < eco->model_count; i++) {
        if (strcmp(eco->models[i].provider_id, src->provider_id) == 0 &&
            strcmp(eco->models[i].id, src->id) == 0) {
            if (src->from_live_api && !eco->models[i].from_live_api) return;
            model_cfg_free_fields(&eco->models[i]);
            eco->models[i] = *src;
            if (src->extra_body_json) eco->models[i].extra_body_json = nya_strdup(src->extra_body_json);
            return;
        }
    }
    if (eco->model_count == eco->model_cap) {
        size_t nc = eco->model_cap ? eco->model_cap * 2 : 32;
        nya_model_cfg *nm = realloc(eco->models, nc * sizeof(nya_model_cfg));
        if (!nm) return;
        eco->models = nm;
        eco->model_cap = nc;
    }
    nya_model_cfg *dst = &eco->models[eco->model_count++];
    *dst = *src;
    if (src->extra_body_json) dst->extra_body_json = nya_strdup(src->extra_body_json);
}

static void parse_model_obj(nya_ecosystem *eco, const nya_json_val *obj,
                            const char *fallback_provider, const char *src_path) {
    if (!obj || obj->type != NYA_JSON_OBJ) return;
    const char *id = nya_json_get_str(obj, "id");
    if (!id || !id[0]) return;
    const char *prov_id = nya_json_get_str(obj, "provider");
    if (!prov_id || !prov_id[0]) prov_id = fallback_provider;
    if (!prov_id || !prov_id[0]) return;

    const nya_provider_cfg *prov = nya_ecosystem_find_provider(eco, prov_id);
    nya_model_cfg m;
    memset(&m, 0, sizeof(m));
    snprintf(m.provider_id, sizeof(m.provider_id), "%.63s", prov_id);
    snprintf(m.id, sizeof(m.id), "%.127s", id);
    const char *name = nya_json_get_str(obj, "name");
    snprintf(m.name, sizeof(m.name), "%.127s", (name && name[0]) ? name : id);
    const char *alias = nya_json_get_str(obj, "alias");
    if (alias) snprintf(m.alias, sizeof(m.alias), "%.63s", alias);
    const char *chat_url = nya_json_get_str(obj, "chat_url");
    if (!chat_url) chat_url = nya_json_get_str(obj, "url");
    if (chat_url) snprintf(m.chat_url, sizeof(m.chat_url), "%.511s", chat_url);
    const char *api_type = nya_json_get_str(obj, "api_type");
    snprintf(m.api_type, sizeof(m.api_type), "%.31s", (api_type && api_type[0]) ? api_type : "chat");

    m.stream = nya_json_get_bool(obj, "stream", prov ? prov->default_stream : 1);
    m.tools = nya_json_get_bool(obj, "tools", prov ? prov->default_tools : 1);
    m.reasoning = nya_json_get_bool(obj, "reasoning", prov ? prov->default_reasoning : 1);
    m.vision = nya_json_get_bool(obj, "vision", 0);

    const char *rm = nya_json_get_str(obj, "reasoning_mode");
    snprintf(m.reasoning_mode, sizeof(m.reasoning_mode), "%.31s",
             (rm && rm[0]) ? rm : (prov ? prov->reasoning_mode : "none"));
    const char *re = nya_json_get_str(obj, "reasoning_effort");
    snprintf(m.reasoning_effort, sizeof(m.reasoning_effort), "%.31s",
             (re && re[0]) ? re : (prov ? prov->reasoning_effort : "high"));
    m.preserve_reasoning_details = nya_json_get_bool(
        obj, "preserve_reasoning_details", prov ? prov->preserve_reasoning_details : 0);

    m.temperature = nya_json_get_num(obj, "temperature", prov ? prov->default_temperature : -1.0);
    m.top_p = nya_json_get_num(obj, "top_p", prov ? prov->default_top_p : -1.0);
    m.max_tokens = (int)nya_json_get_num(obj, "max_tokens", prov ? prov->default_max_tokens : 4096);

    const nya_json_val *eb = nya_json_get(obj, "extra_body");
    if (eb && eb->type == NYA_JSON_OBJ) {
        nya_buf ebuf;
        nya_buf_init(&ebuf);
        if (nya_json_stringify(eb, &ebuf, 0, 0) == 0) {
            m.extra_body_json = nya_buf_detach(&ebuf, NULL);
        } else {
            nya_buf_free(&ebuf);
        }
    }
    snprintf(m.source_file, sizeof(m.source_file), "%.511s", src_path);
    upsert_model(eco, &m);
    free(m.extra_body_json);
}

static void load_api_json(nya_ecosystem *eco) {
    char path[1024];
    snprintf(path, sizeof(path), "%s/api.json", eco->base_dir);
    char *raw = NULL;
    size_t len = 0;
    if (nya_load_file(path, &raw, &len) != 0 || !raw) return;

    char err[128];
    nya_json_val *root = nya_json_parse(raw, err, sizeof(err));
    free(raw);
    if (!root || root->type != NYA_JSON_OBJ) {
        nya_json_free(root);
        return;
    }
    for (size_t i = 0; i < root->u.obj.count; i++) {
        const char *pid = root->u.obj.entries[i].key;
        const nya_json_val *v = root->u.obj.entries[i].val;
        nya_api_entry e;
        memset(&e, 0, sizeof(e));
        snprintf(e.provider_id, sizeof(e.provider_id), "%.63s", pid);
        if (v && v->type == NYA_JSON_STR) {
            snprintf(e.api_key_raw, sizeof(e.api_key_raw), "%.255s", v->u.string);
        } else if (v && v->type == NYA_JSON_OBJ) {
            const char *ak = nya_json_get_str(v, "api_key");
            const char *ev = nya_json_get_str(v, "env");
            const char *hd = nya_json_get_str(v, "header");
            const char *pf = nya_json_get_str(v, "prefix");
            if (ak && ak[0]) snprintf(e.api_key_raw, sizeof(e.api_key_raw), "%.255s", ak);
            else if (ev && ev[0]) snprintf(e.api_key_raw, sizeof(e.api_key_raw), "$%.254s", ev);
            if (hd) snprintf(e.header_override, sizeof(e.header_override), "%.63s", hd);
            if (pf) snprintf(e.prefix_override, sizeof(e.prefix_override), "%.31s", pf);
        } else {
            continue;
        }
        if (eco->api_count == eco->api_cap) {
            size_t nc = eco->api_cap ? eco->api_cap * 2 : 8;
            nya_api_entry *na = realloc(eco->api_keys, nc * sizeof(nya_api_entry));
            if (!na) break;
            eco->api_keys = na;
            eco->api_cap = nc;
        }
        eco->api_keys[eco->api_count++] = e;
    }
    nya_json_free(root);
}

static void load_instructions_md(nya_ecosystem *eco) {
    snprintf(eco->instructions_path, sizeof(eco->instructions_path),
             "%.511s/instructions/instructions.md", eco->base_dir);
    char *raw = NULL;
    size_t len = 0;
    if (nya_load_file(eco->instructions_path, &raw, &len) == 0 && raw) {
        while (len > 0 && (raw[len - 1] == '\n' || raw[len - 1] == '\r' ||
                           raw[len - 1] == ' ' || raw[len - 1] == '\t')) {
            raw[--len] = '\0';
        }
        if (len > 0) eco->default_instructions = raw;
        else free(raw);
    }
}

int nya_ecosystem_load(nya_ecosystem *eco, const char *base_dir) {
    char bdir[512];
    if (base_dir && base_dir[0]) snprintf(bdir, sizeof(bdir), "%s", base_dir);
    else if (eco->base_dir[0]) snprintf(bdir, sizeof(bdir), "%s", eco->base_dir);
    else nya_default_base_dir(bdir, sizeof(bdir));

    nya_ecosystem_free(eco);
    nya_ecosystem_init(eco, bdir);
    nya_ecosystem_ensure_defaults(bdir);

    load_instructions_md(eco);
    load_api_json(eco);

    char pdir[768];
    snprintf(pdir, sizeof(pdir), "%s/providers", eco->base_dir);
    char **pfiles = NULL;
    size_t pcount = 0;
    list_json_files(pdir, &pfiles, &pcount);
    for (size_t i = 0; i < pcount; i++) {
        char *raw = NULL;
        size_t len = 0;
        if (nya_load_file(pfiles[i], &raw, &len) != 0 || !raw) continue;
        char err[128];
        nya_json_val *root = nya_json_parse(raw, err, sizeof(err));
        free(raw);
        if (!root) continue;
        if (root->type == NYA_JSON_OBJ) {
            const nya_json_val *arr = nya_json_get(root, "providers");
            if (arr && arr->type == NYA_JSON_ARRAY) {
                for (size_t k = 0; k < nya_json_arr_len(arr); k++) {
                    parse_provider_obj(eco, nya_json_arr_get(arr, k), pfiles[i]);
                }
            } else {
                parse_provider_obj(eco, root, pfiles[i]);
            }
        } else if (root->type == NYA_JSON_ARRAY) {
            for (size_t k = 0; k < nya_json_arr_len(root); k++) {
                parse_provider_obj(eco, nya_json_arr_get(root, k), pfiles[i]);
            }
        }
        nya_json_free(root);
    }
    free_file_list(pfiles, pcount);

    char mdir[768];
    snprintf(mdir, sizeof(mdir), "%s/models", eco->base_dir);
    char **mfiles = NULL;
    size_t mcount = 0;
    list_json_files(mdir, &mfiles, &mcount);
    for (size_t i = 0; i < mcount; i++) {
        char *raw = NULL;
        size_t len = 0;
        if (nya_load_file(mfiles[i], &raw, &len) != 0 || !raw) continue;
        char err[128];
        nya_json_val *root = nya_json_parse(raw, err, sizeof(err));
        free(raw);
        if (!root) continue;
        if (root->type == NYA_JSON_OBJ) {
            const char *file_prov = nya_json_get_str(root, "provider");
            const nya_json_val *arr = nya_json_get(root, "models");
            if (arr && arr->type == NYA_JSON_ARRAY) {
                for (size_t k = 0; k < nya_json_arr_len(arr); k++) {
                    parse_model_obj(eco, nya_json_arr_get(arr, k), file_prov, mfiles[i]);
                }
            } else {
                parse_model_obj(eco, root, file_prov, mfiles[i]);
            }
        } else if (root->type == NYA_JSON_ARRAY) {
            for (size_t k = 0; k < nya_json_arr_len(root); k++) {
                parse_model_obj(eco, nya_json_arr_get(root, k), NULL, mfiles[i]);
            }
        }
        nya_json_free(root);
    }
    free_file_list(mfiles, mcount);

    eco->config_sig = hash_stat_sig(eco->base_dir);
    return 0;
}

int nya_ecosystem_reload_if_changed(nya_ecosystem *eco, int *reloaded_out) {
    if (reloaded_out) *reloaded_out = 0;
    if (!eco || !eco->base_dir[0]) return -1;
    uint64_t cur = hash_stat_sig(eco->base_dir);
    if (cur != eco->config_sig) {
        char bdir[512];
        snprintf(bdir, sizeof(bdir), "%s", eco->base_dir);
        int rc = nya_ecosystem_load(eco, bdir);
        if (rc == 0 && reloaded_out) *reloaded_out = 1;
        return rc;
    }
    return 0;
}

const nya_provider_cfg *nya_ecosystem_find_provider(const nya_ecosystem *eco, const char *id) {
    if (!eco || !id || !id[0]) return NULL;
    for (size_t i = 0; i < eco->provider_count; i++) {
        if (nya_strcasecmp(eco->providers[i].id, id) == 0) return &eco->providers[i];
    }
    return NULL;
}

const nya_model_cfg *nya_ecosystem_find_model(const nya_ecosystem *eco, const char *query,
                                              const char *hint_provider) {
    if (!eco || !query || !query[0]) return NULL;
    const char *colon = strchr(query, ':');
    char req_prov[64] = "";
    const char *model_q = query;
    int prov_specified = 0;
    if (colon) {
        size_t plen = (size_t)(colon - query);
        if (plen > 0 && plen < sizeof(req_prov)) {
            memcpy(req_prov, query, plen);
            req_prov[plen] = '\0';
            if (nya_ecosystem_find_provider(eco, req_prov)) {
                prov_specified = 1;
                model_q = colon + 1;
            }
        }
    }

    for (int pass = 0; pass < 2; pass++) {
        for (size_t i = 0; i < eco->model_count; i++) {
            const nya_model_cfg *m = &eco->models[i];
            if (prov_specified && nya_strcasecmp(m->provider_id, req_prov) != 0) continue;
            if (!prov_specified && pass == 0 && hint_provider && hint_provider[0] &&
                nya_strcasecmp(m->provider_id, hint_provider) != 0) {
                continue;
            }
            if (strcmp(m->id, model_q) == 0 ||
                (m->alias[0] && nya_strcasecmp(m->alias, model_q) == 0)) {
                return m;
            }
        }
    }
    for (int pass = 0; pass < 2; pass++) {
        for (size_t i = 0; i < eco->model_count; i++) {
            const nya_model_cfg *m = &eco->models[i];
            if (prov_specified && nya_strcasecmp(m->provider_id, req_prov) != 0) continue;
            if (!prov_specified && pass == 0 && hint_provider && hint_provider[0] &&
                nya_strcasecmp(m->provider_id, hint_provider) != 0) {
                continue;
            }
            if (nya_strcasestr(m->id, model_q) || nya_strcasestr(m->name, model_q)) {
                return m;
            }
        }
    }
    return NULL;
}

const char *nya_ecosystem_resolve_api_key(const nya_ecosystem *eco, const char *provider_id,
                                          const char **out_header, const char **out_prefix) {
    const nya_provider_cfg *prov = nya_ecosystem_find_provider(eco, provider_id);
    if (out_header) *out_header = prov && prov->auth_header[0] ? prov->auth_header : "Authorization";
    if (out_prefix) *out_prefix = prov ? prov->auth_prefix : "Bearer ";

    if (eco && provider_id) {
        for (size_t i = 0; i < eco->api_count; i++) {
            if (nya_strcasecmp(eco->api_keys[i].provider_id, provider_id) == 0) {
                const nya_api_entry *e = &eco->api_keys[i];
                if (out_header && e->header_override[0]) *out_header = e->header_override;
                if (out_prefix && e->prefix_override[0]) *out_prefix = e->prefix_override;
                const char *raw = e->api_key_raw;
                if (raw[0] == '$') {
                    const char *v = getenv(raw + 1);
                    return (v && v[0]) ? v : NULL;
                }
                if (strncmp(raw, "env:", 4) == 0) {
                    const char *v = getenv(raw + 4);
                    return (v && v[0]) ? v : NULL;
                }
                return raw[0] ? raw : NULL;
            }
        }
    }
    if (prov && prov->env_key[0]) {
        const char *v = getenv(prov->env_key);
        return (v && v[0]) ? v : NULL;
    }
    return NULL;
}

int nya_ecosystem_provider_has_auth(const nya_ecosystem *eco, const char *provider_id) {
    if (!eco || !provider_id || !provider_id[0]) return 0;
    const nya_provider_cfg *prov = nya_ecosystem_find_provider(eco, provider_id);
    if (nya_ecosystem_resolve_api_key(eco, provider_id, NULL, NULL) != NULL) return 1;
    /* Unauthenticated provider: only unlocked if provider defines NO env_key and api.json has no unset $ENV */
    if (prov && prov->env_key[0] == '\0') {
        for (size_t i = 0; i < eco->api_count; i++) {
            if (nya_strcasecmp(eco->api_keys[i].provider_id, provider_id) == 0) {
                const char *raw = eco->api_keys[i].api_key_raw;
                if (raw[0] == '$' || strncmp(raw, "env:", 4) == 0) return 0;
                return 1;
            }
        }
        return 1;
    }
    return 0;
}

int nya_ecosystem_upsert_live_model(nya_ecosystem *eco, const nya_model_cfg *m) {
    upsert_model(eco, m);
    return 0;
}

static void append_model_json_obj(nya_buf *b, const nya_model_cfg *m, int indent) {
    char pad[32] = "";
    for (int i = 0; i < indent && i < 15; i++) strcat(pad, "  ");
    nya_buf_appendf(b, "%s{\n", pad);
    nya_buf_appendf(b, "%s  \"id\": ", pad);
    nya_buf_append_json_str(b, m->id);
    nya_buf_appendf(b, ",\n%s  \"name\": ", pad);
    nya_buf_append_json_str(b, m->name[0] ? m->name : m->id);
    if (m->alias[0]) {
        nya_buf_appendf(b, ",\n%s  \"alias\": ", pad);
        nya_buf_append_json_str(b, m->alias);
    }
    if (m->chat_url[0]) {
        nya_buf_appendf(b, ",\n%s  \"chat_url\": ", pad);
        nya_buf_append_json_str(b, m->chat_url);
    }
    if (m->api_type[0] && strcmp(m->api_type, "chat") != 0) {
        nya_buf_appendf(b, ",\n%s  \"api_type\": ", pad);
        nya_buf_append_json_str(b, m->api_type);
    }
    nya_buf_appendf(b, ",\n%s  \"stream\": %s", pad, m->stream ? "true" : "false");
    nya_buf_appendf(b, ",\n%s  \"tools\": %s", pad, m->tools ? "true" : "false");
    nya_buf_appendf(b, ",\n%s  \"reasoning\": %s", pad, m->reasoning ? "true" : "false");
    nya_buf_appendf(b, ",\n%s  \"vision\": %s", pad, m->vision ? "true" : "false");
    if (m->reasoning_mode[0] && strcmp(m->reasoning_mode, "none") != 0) {
        nya_buf_appendf(b, ",\n%s  \"reasoning_mode\": ", pad);
        nya_buf_append_json_str(b, m->reasoning_mode);
        if (strcmp(m->reasoning_mode, "reasoning_effort") == 0 && m->reasoning_effort[0]) {
            nya_buf_appendf(b, ",\n%s  \"reasoning_effort\": ", pad);
            nya_buf_append_json_str(b, m->reasoning_effort);
        }
    }
    if (m->preserve_reasoning_details) {
        nya_buf_appendf(b, ",\n%s  \"preserve_reasoning_details\": true", pad);
    }
    if (m->temperature >= 0.0) {
        nya_buf_appendf(b, ",\n%s  \"temperature\": %.2f", pad, m->temperature);
    }
    if (m->top_p >= 0.0) {
        nya_buf_appendf(b, ",\n%s  \"top_p\": %.2f", pad, m->top_p);
    }
    if (m->max_tokens > 0) {
        nya_buf_appendf(b, ",\n%s  \"max_tokens\": %d", pad, m->max_tokens);
    }
    if (m->extra_body_json && m->extra_body_json[0]) {
        nya_buf_appendf(b, ",\n%s  \"extra_body\": %s", pad, m->extra_body_json);
    }
    nya_buf_appendf(b, "\n%s}", pad);
}

int nya_ecosystem_save_model(nya_ecosystem *eco, const nya_model_cfg *m, const char *target_file) {
    if (!eco || !m || !m->id[0] || !m->provider_id[0]) return -1;
    char path[1024];
    if (target_file && target_file[0]) {
        snprintf(path, sizeof(path), "%.1023s", target_file);
    } else if (m->source_file[0]) {
        snprintf(path, sizeof(path), "%.1023s", m->source_file);
    } else {
        snprintf(path, sizeof(path), "%s/models/%s.json", eco->base_dir, m->provider_id);
    }

    nya_model_cfg copy = *m;
    copy.from_live_api = 0;
    snprintf(copy.source_file, sizeof(copy.source_file), "%.511s", path);
    upsert_model(eco, &copy);

    nya_buf out;
    nya_buf_init(&out);
    nya_buf_append_str(&out, "{\n  \"provider\": ");
    nya_buf_append_json_str(&out, m->provider_id);
    nya_buf_append_str(&out, ",\n  \"models\": [\n");
    int first = 1;
    for (size_t i = 0; i < eco->model_count; i++) {
        const nya_model_cfg *it = &eco->models[i];
        if (it->from_live_api) continue;
        if (strcmp(it->source_file, path) != 0) continue;
        if (!first) nya_buf_append_str(&out, ",\n");
        first = 0;
        append_model_json_obj(&out, it, 2);
    }
    nya_buf_append_str(&out, "\n  ]\n}\n");
    int rc = nya_write_file_atomic(path, out.data, out.len);
    nya_buf_free(&out);
    eco->config_sig = hash_stat_sig(eco->base_dir);
    return rc;
}

int nya_ecosystem_save_provider(nya_ecosystem *eco, const nya_provider_cfg *p) {
    if (!eco || !p || !p->id[0]) return -1;
    char path[1024];
    snprintf(path, sizeof(path), "%s/providers/%s.json", eco->base_dir, p->id);
    nya_buf out;
    nya_buf_init(&out);
    nya_buf_append_str(&out, "{\n  \"id\": ");
    nya_buf_append_json_str(&out, p->id);
    nya_buf_append_str(&out, ",\n  \"name\": ");
    nya_buf_append_json_str(&out, p->name[0] ? p->name : p->id);
    nya_buf_append_str(&out, ",\n  \"chat_url\": ");
    nya_buf_append_json_str(&out, p->chat_url);
    if (p->models_url[0]) {
        nya_buf_append_str(&out, ",\n  \"models_url\": ");
        nya_buf_append_json_str(&out, p->models_url);
    }
    if (p->env_key[0]) {
        nya_buf_append_str(&out, ",\n  \"env_key\": ");
        nya_buf_append_json_str(&out, p->env_key);
    }
    nya_buf_append_str(&out, ",\n  \"auth_header\": ");
    nya_buf_append_json_str(&out, p->auth_header[0] ? p->auth_header : "Authorization");
    nya_buf_append_str(&out, ",\n  \"auth_prefix\": ");
    nya_buf_append_json_str(&out, p->auth_prefix);
    nya_buf_append_str(&out, ",\n  \"reasoning_mode\": ");
    nya_buf_append_json_str(&out, p->reasoning_mode[0] ? p->reasoning_mode : "none");
    if (p->reasoning_effort[0]) {
        nya_buf_append_str(&out, ",\n  \"reasoning_effort\": ");
        nya_buf_append_json_str(&out, p->reasoning_effort);
    }
    nya_buf_appendf(&out, ",\n  \"preserve_reasoning_details\": %s",
                    p->preserve_reasoning_details ? "true" : "false");
    nya_buf_appendf(&out, ",\n  \"stream\": %s", p->default_stream ? "true" : "false");
    nya_buf_appendf(&out, ",\n  \"tools\": %s", p->default_tools ? "true" : "false");
    nya_buf_appendf(&out, ",\n  \"reasoning\": %s", p->default_reasoning ? "true" : "false");
    if (p->default_temperature >= 0.0) {
        nya_buf_appendf(&out, ",\n  \"temperature\": %.2f", p->default_temperature);
    }
    if (p->default_top_p >= 0.0) {
        nya_buf_appendf(&out, ",\n  \"top_p\": %.2f", p->default_top_p);
    }
    if (p->default_max_tokens > 0) {
        nya_buf_appendf(&out, ",\n  \"max_tokens\": %d", p->default_max_tokens);
    }
    nya_buf_append_str(&out, "\n}\n");
    int rc = nya_write_file_atomic(path, out.data, out.len);
    nya_buf_free(&out);
    if (rc == 0) {
        nya_provider_cfg copy = *p;
        snprintf(copy.source_file, sizeof(copy.source_file), "%.511s", path);
        upsert_provider(eco, &copy);
        eco->config_sig = hash_stat_sig(eco->base_dir);
    }
    return rc;
}

int nya_ecosystem_set_api_key(nya_ecosystem *eco, const char *provider_id, const char *key_or_env) {
    if (!eco || !provider_id || !provider_id[0] || !key_or_env) return -1;
    int updated = 0;
    for (size_t i = 0; i < eco->api_count; i++) {
        if (nya_strcasecmp(eco->api_keys[i].provider_id, provider_id) == 0) {
            snprintf(eco->api_keys[i].api_key_raw, sizeof(eco->api_keys[i].api_key_raw),
                     "%.255s", key_or_env);
            updated = 1;
            break;
        }
    }
    if (!updated) {
        if (eco->api_count == eco->api_cap) {
            size_t nc = eco->api_cap ? eco->api_cap * 2 : 8;
            nya_api_entry *na = realloc(eco->api_keys, nc * sizeof(nya_api_entry));
            if (!na) return -1;
            eco->api_keys = na;
            eco->api_cap = nc;
        }
        nya_api_entry *e = &eco->api_keys[eco->api_count++];
        memset(e, 0, sizeof(*e));
        snprintf(e->provider_id, sizeof(e->provider_id), "%.63s", provider_id);
        snprintf(e->api_key_raw, sizeof(e->api_key_raw), "%.255s", key_or_env);
    }

    char path[1024];
    snprintf(path, sizeof(path), "%s/api.json", eco->base_dir);
    nya_buf out;
    nya_buf_init(&out);
    nya_buf_append_str(&out, "{\n");
    for (size_t i = 0; i < eco->api_count; i++) {
        if (i > 0) nya_buf_append_str(&out, ",\n");
        nya_buf_append_str(&out, "  ");
        nya_buf_append_json_str(&out, eco->api_keys[i].provider_id);
        nya_buf_append_str(&out, ": ");
        nya_buf_append_json_str(&out, eco->api_keys[i].api_key_raw);
    }
    nya_buf_append_str(&out, "\n}\n");
    int rc = nya_write_file_atomic(path, out.data, out.len);
    nya_buf_free(&out);
    eco->config_sig = hash_stat_sig(eco->base_dir);
    return rc;
}
