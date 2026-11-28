import std;
import os;
import json;
import nya_buf;
import nya_json;

struct ProviderCfg {
    id: u8[..64],
    name: u8[..128],
    chat_url: u8[..512],
    models_url: u8[..512],
    env_key: u8[..64],
    auth_header: u8[..64],
    auth_prefix: u8[..32],
    reasoning_mode: u8[..32],
    reasoning_effort: u8[..32],
    preserve_reasoning_details: bool = false,
    default_stream: bool = true,
    default_tools: bool = true,
    default_reasoning: bool = true,
    default_temperature: f64 = -1.0,
    default_top_p: f64 = -1.0,
    default_max_tokens: i64 = 4096,
    extra_header_keys: u8[..64][8],
    extra_header_vals: u8[..256][8],
    extra_header_count: i64 = 0,
    source_file: u8[..512]
}

struct ModelCfg {
    provider_id: u8[..64],
    id: u8[..128],
    name: u8[..128],
    alias: u8[..64],
    chat_url: u8[..512],
    api_type: u8[..32],
    stream: bool = true,
    tools: bool = true,
    reasoning: bool = true,
    vision: bool = false,
    reasoning_mode: u8[..32],
    reasoning_effort: u8[..32],
    preserve_reasoning_details: bool = false,
    temperature: f64 = -1.0,
    top_p: f64 = -1.0,
    max_tokens: i64 = 4096,
    extra_body: Span,
    source_file: u8[..512],
    from_live_api: bool = false
}

struct ApiEntry {
    provider_id: u8[..64],
    api_key_raw: u8[..256],
    header_override: u8[..64],
    prefix_override: u8[..32]
}

struct Ecosystem {
    base_dir: u8[..512],
    instructions_path: u8[..1024],
    default_instructions: u8[>..]&,
    arena: u8[>..]&,
    providers: ProviderCfg[>..]&,
    models: ModelCfg[>..]&,
    api_keys: ApiEntry[>..]&,
    config_sig: u64 = 0
}

let MANUAL_STE100 = """
# nyaswarm Configuration Manual (ASD-STE100)

## 1. Purpose and Scope

This manual tells you how to add a custom provider and a custom model to nyaswarm.
The binary sends JSON payloads over HTTPS to a provider endpoint.
The binary receives JSON or Server-Sent Events (SSE) responses from that endpoint.
The binary stores conversation data in transparent JSONL session files.
Future releases will expand file read/write, shell command, and Python execution tools after proof of concept.

## 2. Folder Structure

nyaswarm stores all configuration files in `~/.nyaswarm`:

- `~/.nyaswarm/api.json`: Stores API tokens for each provider ID.
- `~/.nyaswarm/providers/*.json`: Defines provider endpoints and request defaults.
- `~/.nyaswarm/models/*.json`: Defines models as subsets of a provider ID.
- `~/.nyaswarm/instructions/instructions.md`: Stores the default system instructions.
- `~/.nyaswarm/sessions/*.jsonl`: Stores the conversation history.

The binary monitors these configuration files for changes.
When you save a file, the binary reloads the configuration automatically.

## 3. Add a Provider Token in `api.json`

The binary locks models for a provider when no token is present.
Locked models appear in grey in the model selector.

1. Open `~/.nyaswarm/api.json`.
2. Add a key-value pair with the provider ID as the key.
3. Set the value to a literal token string or an environment variable reference (`"$ENV_NAME"`).
4. Save the file.

Example:

```json
{
  "openrouter": "sk-or-v1-...",
  "groq": "$GROQ_API_KEY",
  "my_provider": "token-value"
}
```

For a local endpoint that does not use authentication, set `"env_key": ""` in the provider file and `"my_provider": ""` in `api.json`.

## 4. Add a Custom Provider File

1. Create a file named `~/.nyaswarm/providers/<provider_id>.json`.
2. Add a JSON object with the parameters from Table 1.
3. Save the file.

### Table 1: Provider Parameters

| Parameter | Type | Default | Description |
|---|---|---|---|
| `id` | string | required | Unique provider identifier (example: `my_provider`). |
| `name` | string | `id` | Display name in the user interface. |
| `chat_url` | string | required | Full HTTPS URL for chat completions. |
| `models_url` | string | `""` | Optional URL for `GET /models` catalog refresh. |
| `env_key` | string | `""` | Fallback environment variable name if `api.json` has no entry. |
| `auth_header` | string | `"Authorization"` | HTTP header name for the API token. |
| `auth_prefix` | string | `"Bearer "` | Prefix placed before the token value. |
| `reasoning_mode` | string | `"none"` | Set to `"none"`, `"openrouter_object"`, or `"reasoning_effort"`. |
| `reasoning_effort` | string | `"high"` | Effort value sent when `reasoning_mode` is `"reasoning_effort"`. |
| `preserve_reasoning_details` | boolean | `false` | Set to `true` to keep `reasoning_details` across turns. |
| `stream` | boolean | `true` | Default streaming setting for models under this provider. |
| `tools` | boolean | `true` | Default tool-calling setting for models under this provider. |
| `reasoning` | boolean | `true` | Default reasoning setting for models under this provider. |
| `temperature` | number | omitted | Default sampling temperature (omit or negative to skip). |
| `top_p` | number | omitted | Default nucleus sampling value. |
| `max_tokens` | integer | `4096` | Default maximum output tokens. |
| `extra_headers` | object | `{}` | Optional map of extra HTTP header strings. |

Example provider file (`~/.nyaswarm/providers/custom_ai.json`):

```json
{
  "id": "custom_ai",
  "name": "Custom AI",
  "chat_url": "https://api.example.com/v1/chat/completions",
  "env_key": "CUSTOM_AI_KEY",
  "auth_header": "Authorization",
  "auth_prefix": "Bearer ",
  "reasoning_mode": "none",
  "stream": true,
  "tools": false
}
```

## 5. Add a Custom Model File

Each model inherits defaults from its provider file and overrides incompatible flags.

1. Create or open `~/.nyaswarm/models/<provider_id>.json`.
2. Set `"provider"` to the matching provider ID.
3. Add model objects inside the `"models"` array using Table 2.
4. Save the file.

### Table 2: Model Parameters

| Parameter | Type | Description |
|---|---|---|
| `id` | string | Required model identifier sent in the JSON `"model"` field. |
| `name` | string | Optional display name. |
| `alias` | string | Optional short name for `/model <alias>` or `--model <alias>`. |
| `chat_url` | string | Optional endpoint URL override for this model only. |
| `api_type` | string | Set to `"chat"` (default) or `"embeddings"`. |
| `stream` | boolean | Set to `false` if the endpoint rejects `"stream": true`. |
| `tools` | boolean | Set to `false` if the endpoint rejects `"tools"` schemas. |
| `reasoning` | boolean | Set to `false` to omit reasoning fields. |
| `vision` | boolean | Set to `true` if the model accepts `image_url` data. |
| `reasoning_mode` | string | Overrides the provider `reasoning_mode`. |
| `reasoning_effort` | string | Overrides the provider `reasoning_effort`. |
| `temperature` | number | Overrides sampling temperature. |
| `top_p` | number | Overrides `top_p`. |
| `max_tokens` | integer | Overrides `max_tokens`. |
| `extra_body` | object | Key-value pairs merged directly into the top-level JSON payload. |

Example model file (`~/.nyaswarm/models/custom_ai.json`):

```json
{
  "provider": "custom_ai",
  "models": [
    {
      "id": "custom-chat-v1",
      "alias": "cchat",
      "stream": false,
      "tools": false,
      "reasoning": false,
      "temperature": 0.5,
      "max_tokens": 1024,
      "extra_body": {
        "seed": 0
      }
    }
  ]
}
```

## 6. Interactive Commands

- Run `/model` or press `Ctrl+O` to open the model selector.
- Press `Ctrl+A` in the model selector to open the Add Model form.
- Press `Ctrl+S` or `Ctrl+T` on a model row to toggle `stream` or `tools`.
- Run `/set-key <provider> <token>` to save a token to `~/.nyaswarm/api.json`.
- Run `/config` to inspect loaded providers, token status, and model flags.

""";

fn default_base_dir(out: u8[>..]&) {
    var ev: u8[>..] = [];
    if env("NYASWARM_HOME", ev) && ev.len > 0 {
        out.append(ev);
        return;
    }
    var hm: u8[>..] = [];
    if env("HOME", hm) && hm.len > 0 {
        format(out, hm, "/.nyaswarm");
        return;
    }
    out.append(".nyaswarm");
}

fn ecosystem_init(eco: Ecosystem&, base_dir: const u8[:]) {
    eco.base_dir.clear();
    eco.instructions_path.clear();
    eco.default_instructions.clear();
    eco.arena.clear();
    eco.providers.clear();
    eco.models.clear();
    eco.api_keys.clear();
    eco.config_sig = 0;
    if base_dir.len > 0 {
        set_cap_str(eco.base_dir, base_dir);
    } else {
        var b: u8[>..] = [];
        default_base_dir(b);
        set_cap_str(eco.base_dir, b);
    }
}

fn dir_has_json(dir_path: const u8[:]) -> bool {
    var names: u8[>..] = [];
    if !list_dir(dir_path, names) { return false; }
    var found = false;
    each_split(names, '\n') { name =>
        if name.len > 5 && ends_with(name, ".json") {
            found = true;
        }
    };
    return found;
}

fn ecosystem_write_defaults(base_dir: const u8[:], overwrite_models_and_manual: bool) -> bool {
    var bdir: u8[>..] = [];
    if base_dir.len > 0 { bdir.append(base_dir); }
    else { default_base_dir(bdir); }

    let prov_dir = str(bdir, "/providers");
    let mod_dir = str(bdir, "/models");
    let sess_dir = str(bdir, "/sessions");
    let inst_dir = str(bdir, "/instructions");

    if !ensure_dir_recursive(bdir) || !ensure_dir_recursive(prov_dir) ||
       !ensure_dir_recursive(mod_dir) || !ensure_dir_recursive(sess_dir) ||
       !ensure_dir_recursive(inst_dir) {
        return false;
    }

    let inst_path = str(inst_dir, "/instructions.md");
    if !file_exists(inst_path) {
        let inst_default = """
            You are nyaswarm, a helpful, concise AI assistant running inside a lightweight Goose agentic harness.
            When tools are enabled, inspect files accurately before answering.
            """;
        write_file_atomic(inst_path, inst_default);
    }

    let man_path = str(bdir, "/MANUAL.md");
    if overwrite_models_and_manual || !file_exists(man_path) {
        write_file_atomic(man_path, MANUAL_STE100);
    }

    let api_path = str(bdir, "/api.json");
    if !file_exists(api_path) {
        let api_default = """
            {
              "openrouter": "$OPENROUTER_API_KEY",
              "groq": "$GROQ_API_KEY",
              "nvidia": "$NVIDIA_API_KEY"
            }

            """;
        write_file_atomic(api_path, api_default);
    }

    if overwrite_models_and_manual || !dir_has_json(prov_dir) {
        let p_or = """
            {
              "id": "openrouter",
              "name": "OpenRouter",
              "chat_url": "https://openrouter.ai/api/v1/chat/completions",
              "models_url": "https://openrouter.ai/api/v1/models",
              "env_key": "OPENROUTER_API_KEY",
              "auth_header": "Authorization",
              "auth_prefix": "Bearer ",
              "reasoning_mode": "openrouter_object",
              "preserve_reasoning_details": true,
              "stream": true,
              "tools": true,
              "reasoning": true,
              "extra_headers": {
                "X-Title": "nyaswarm"
              }
            }

            """;
        write_file_atomic(str(prov_dir, "/openrouter.json"), p_or);

        let p_groq = """
            {
              "id": "groq",
              "name": "Groq",
              "chat_url": "https://api.groq.com/openai/v1/chat/completions",
              "models_url": "https://api.groq.com/openai/v1/models",
              "env_key": "GROQ_API_KEY",
              "auth_header": "Authorization",
              "auth_prefix": "Bearer ",
              "reasoning_mode": "none",
              "preserve_reasoning_details": false,
              "stream": true,
              "tools": true,
              "reasoning": true
            }

            """;
        write_file_atomic(str(prov_dir, "/groq.json"), p_groq);

        let p_nv = """
            {
              "id": "nvidia",
              "name": "NVIDIA NIM",
              "chat_url": "https://integrate.api.nvidia.com/v1/chat/completions",
              "models_url": "https://integrate.api.nvidia.com/v1/models",
              "env_key": "NVIDIA_API_KEY",
              "auth_header": "Authorization",
              "auth_prefix": "Bearer ",
              "reasoning_mode": "reasoning_effort",
              "reasoning_effort": "high",
              "preserve_reasoning_details": false,
              "stream": true,
              "tools": true,
              "reasoning": true,
              "temperature": 0.5,
              "top_p": 1.0,
              "max_tokens": 4096
            }

            """;
        write_file_atomic(str(prov_dir, "/nvidia.json"), p_nv);
    }

    if overwrite_models_and_manual || !dir_has_json(mod_dir) {
        let m_or = """
            {
              "provider": "openrouter",
              "models": [
                {
                  "id": "deepseek/deepseek-v4.1-flash-1017",
                  "name": "DeepSeek V4.1 Flash",
                  "alias": "deepseek",
                  "stream": true,
                  "tools": true,
                  "reasoning": true,
                  "vision": false
                },
                {
                  "id": "openai/gpt-6.2-astra-pro",
                  "name": "GPT 6.2 Astra Pro",
                  "alias": "astra",
                  "stream": true,
                  "tools": true,
                  "reasoning": false,
                  "vision": false
                },
                {
                  "id": "xiaomi/mimo-v2.6-flash-mopd",
                  "name": "MiMo V2.6 Flash MOPD",
                  "alias": "mimo",
                  "stream": true,
                  "tools": true,
                  "reasoning": false,
                  "vision": false
                }
              ]
            }

            """;
        write_file_atomic(str(mod_dir, "/openrouter.json"), m_or);

        let m_groq = """
            {
              "provider": "groq",
              "models": [
                {
                  "id": "qwen/qwen3.8-27b",
                  "name": "Qwen 3.8 27B",
                  "alias": "qwen",
                  "stream": true,
                  "tools": true,
                  "reasoning": true,
                  "vision": true,
                  "max_tokens": 16384
                },
                {
                  "id": "openai/gpt-oss-120b",
                  "name": "GPT OSS 120B",
                  "alias": "oss-120b",
                  "stream": true,
                  "tools": true,
                  "reasoning": true,
                  "vision": false
                },
                {
                  "id": "openai/gpt-oss-20b",
                  "name": "GPT OSS 20B",
                  "alias": "oss-20b",
                  "stream": true,
                  "tools": true,
                  "reasoning": true,
                  "vision": false
                },
                {
                  "id": "openai/gpt-oss-safeguard-20b",
                  "name": "Safety GPT OSS 20B",
                  "alias": "safeguard-20b",
                  "stream": true,
                  "tools": true,
                  "reasoning": true,
                  "vision": false
                },
                {
                  "id": "allam-2-7b",
                  "name": "ALLaM-2-7b",
                  "alias": "allam",
                  "stream": true,
                  "tools": false,
                  "reasoning": false,
                  "vision": false,
                  "max_tokens": 4096
                },
                {
                  "id": "meta-llama/llama-prompt-guard-2-86m",
                  "name": "Prompt Guard 2 86M",
                  "alias": "guard-86m",
                  "stream": true,
                  "tools": false,
                  "reasoning": false,
                  "vision": false,
                  "max_tokens": 512
                },
                {
                  "id": "meta-llama/llama-prompt-guard-2-22m",
                  "name": "Llama Prompt Guard 2 22M",
                  "alias": "guard-22m",
                  "stream": true,
                  "tools": false,
                  "reasoning": false,
                  "vision": false,
                  "max_tokens": 512
                }
              ]
            }

            """;
        write_file_atomic(str(mod_dir, "/groq.json"), m_groq);

        let m_nv = """
            {
              "provider": "nvidia",
              "models": [
                {
                  "id": "mistralai/mistral-large-4-1t-a52b",
                  "name": "Mistral Large 4 1T",
                  "alias": "mistral",
                  "stream": true,
                  "tools": true,
                  "reasoning": true,
                  "reasoning_mode": "reasoning_effort",
                  "reasoning_effort": "high",
                  "vision": true,
                  "temperature": 0.5,
                  "top_p": 1.0,
                  "max_tokens": 4096
                },
                {
                  "id": "z-ai/glm-5.3-flash",
                  "name": "GLM 5.3 Flash",
                  "alias": "glm",
                  "stream": false,
                  "tools": false,
                  "reasoning": false,
                  "vision": false,
                  "temperature": 0.5,
                  "top_p": 1.0,
                  "max_tokens": 1024,
                  "extra_body": {"frequency_penalty": 0, "presence_penalty": 0, "seed": 0}
                },
                {
                  "id": "moonshotai/kimi-k3.1-pro",
                  "name": "Kimi K3.1 Pro",
                  "alias": "kimi",
                  "stream": true,
                  "tools": true,
                  "reasoning": true,
                  "reasoning_mode": "reasoning_effort",
                  "reasoning_effort": "low",
                  "vision": true,
                  "max_tokens": 16384,
                  "extra_body": {"seed": 0}
                },
                {
                  "id": "poolside/laguna-xs-2.1",
                  "name": "Laguna XS 2.1",
                  "alias": "laguna",
                  "stream": true,
                  "tools": false,
                  "reasoning": false,
                  "vision": false,
                  "temperature": 1.0,
                  "top_p": 0.95,
                  "max_tokens": 8192
                },
                {
                  "id": "minimaxai/minimax-m3.1-flash",
                  "name": "MiniMax M3.1 Flash",
                  "alias": "minimax",
                  "stream": true,
                  "tools": false,
                  "reasoning": false,
                  "vision": true,
                  "temperature": 1.0,
                  "top_p": 0.95,
                  "max_tokens": 16384,
                  "extra_body": {"seed": 0}
                },
                {
                  "id": "nvidia/nemotron-3.5-embed-1b",
                  "name": "Nemotron 3.5 Embed 1B",
                  "alias": "nemotron-embed",
                  "chat_url": "https://integrate.api.nvidia.com/v1/embeddings",
                  "api_type": "embeddings",
                  "stream": false,
                  "tools": false,
                  "reasoning": false,
                  "vision": true,
                  "extra_body": {"modality": "text_image", "input_type": "passage", "encoding_format": "float", "truncate": "END"}
                }
              ]
            }

            """;
        write_file_atomic(str(mod_dir, "/nvidia.json"), m_nv);
    }
    return true;
}

fn ecosystem_ensure_defaults(base_dir: const u8[:]) -> bool {
    return ecosystem_write_defaults(base_dir, false);
}

fn hash_fnv_bytes(var h: u64, data: const u8[:]) -> u64 {
    for b in data {
        h ^= b;
        h *= 1099511628211;
    }
    return h;
}

fn hash_stat_sig(base_dir: const u8[:]) -> u64 {
    var h: u64 = 1469598103934665603;
    var mt: i64 = 0;
    var sz: i64 = 0;
    var isd: i32 = 0;
    var isr: i32 = 0;
    var isl: i32 = 0;

    let api_p = str(base_dir, "/api.json");
    if posix_file_stat(api_p, mt, sz, isd, isr, isl) == 0 {
        h ^= (mt as! u64) ^ ((sz as! u64) << 16);
        h *= 1099511628211;
    }
    let inst_p = str(base_dir, "/instructions/instructions.md");
    if posix_file_stat(inst_p, mt, sz, isd, isr, isl) == 0 {
        h ^= (mt as! u64) ^ ((sz as! u64) << 24);
        h *= 1099511628211;
    }

    for sub in ["providers", "models"] {
        let dir_p = str(base_dir, "/", sub);
        var names: u8[>..] = [];
        list_dir(dir_p, names);
        var count: u64 = 0;
        each_split(names, '\n') { name =>
            if name.len > 5 && ends_with(name, ".json") { count += 1; }
        };
        h ^= count;
        h *= 1099511628211;
        each_split(names, '\n') { name =>
            if name.len > 5 && ends_with(name, ".json") {
                let full = str(dir_p, "/", name);
                if posix_file_stat(full, mt, sz, isd, isr, isl) == 0 {
                    h = hash_fnv_bytes(h, full);
                    h ^= (mt as! u64) ^ ((sz as! u64) << 16);
                    h *= 1099511628211;
                }
            }
        };
    }
    return h;
}

fn ecosystem_find_provider(eco: Ecosystem&, id: const u8[:]) -> ProviderCfg? {
    if id.len == 0 { return null; }
    for &p in eco.providers {
        if strcasecmp_ascii(p.id, id) == 0 { return p; }
    }
    return null;
}

fn upsert_provider(eco: Ecosystem&, src: ProviderCfg&) {
    if src.id.len == 0 { return; }
    for &p in eco.providers {
        if p.id == src.id {
            p = src;
            return;
        }
    }
    eco.providers.push(src);
}

fn parse_provider_obj(eco: Ecosystem&, obj: json::Node?, src_path: const u8[:]) {
    if !j_is_obj(obj) { return; }
    let id, has_id = j_get_str(obj, "id");
    if !has_id || id.len == 0 { return; }

    var p = ProviderCfg { .. };
    set_cap_str(p.id, id);
    let name, has_name = j_get_str(obj, "name");
    set_cap_str(p.name, if has_name && name.len > 0 { name } else { id });

    var chat_url, has_cu = j_get_str(obj, "chat_url");
    if !has_cu { chat_url, has_cu = j_get_str(obj, "url"); }
    if has_cu { set_cap_str(p.chat_url, chat_url); }

    let murl, has_mu = j_get_str(obj, "models_url");
    if has_mu { set_cap_str(p.models_url, murl); }
    let ek, has_ek = j_get_str(obj, "env_key");
    if has_ek { set_cap_str(p.env_key, ek); }
    let ah, has_ah = j_get_str(obj, "auth_header");
    set_cap_str(p.auth_header, if has_ah && ah.len > 0 { ah } else { "Authorization" });
    let ap, has_ap = j_get_str(obj, "auth_prefix");
    set_cap_str(p.auth_prefix, if has_ap { ap } else { "Bearer " });
    let rm, has_rm = j_get_str(obj, "reasoning_mode");
    set_cap_str(p.reasoning_mode, if has_rm && rm.len > 0 { rm } else { "none" });
    let re, has_re = j_get_str(obj, "reasoning_effort");
    set_cap_str(p.reasoning_effort, if has_re && re.len > 0 { re } else { "high" });

    p.preserve_reasoning_details = j_get_bool(obj, "preserve_reasoning_details", false);
    p.default_stream = j_get_bool(obj, "stream", true);
    p.default_tools = j_get_bool(obj, "tools", true);
    p.default_reasoning = j_get_bool(obj, "reasoning", true);
    p.default_temperature = j_get_f64(obj, "temperature", -1.0);
    p.default_top_p = j_get_f64(obj, "top_p", -1.0);
    p.default_max_tokens = j_get_i64(obj, "max_tokens", 4096);
    set_cap_str(p.source_file, src_path);

    let eh = json::member(obj, "extra_headers");
    if j_is_obj(eh) {
        assert(eh);
        var cur = eh.first;
        while cur && p.extra_header_count < 8 {
            let hv, hok = json::as_string(cur);
            if hok {
                let idx = p.extra_header_count;
                set_cap_str(p.extra_header_keys[idx], cur.key);
                set_cap_str(p.extra_header_vals[idx], hv);
                p.extra_header_count += 1;
            }
            cur .= cur.next;
        }
    }
    upsert_provider(eco, p);
}

fn upsert_model(eco: Ecosystem&, src: ModelCfg&) {
    if src.id.len == 0 || src.provider_id.len == 0 { return; }
    for &m in eco.models {
        if m.provider_id == src.provider_id && m.id == src.id {
            if src.from_live_api && !m.from_live_api { return; }
            m = src;
            return;
        }
    }
    eco.models.push(src);
}

fn parse_model_obj(eco: Ecosystem&, obj: json::Node?, fallback_prov: const u8[:], src_path: const u8[:]) {
    if !j_is_obj(obj) { return; }
    let id, has_id = j_get_str(obj, "id");
    if !has_id || id.len == 0 { return; }
    var prov_id, has_p = j_get_str(obj, "provider");
    if !has_p || prov_id.len == 0 { prov_id = fallback_prov; }
    if prov_id.len == 0 { return; }

    let prov = ecosystem_find_provider(eco, prov_id);
    var m = ModelCfg { .. };
    set_cap_str(m.provider_id, prov_id);
    set_cap_str(m.id, id);
    let name, has_name = j_get_str(obj, "name");
    set_cap_str(m.name, if has_name && name.len > 0 { name } else { id });
    let alias, has_al = j_get_str(obj, "alias");
    if has_al { set_cap_str(m.alias, alias); }
    var curl, has_cu = j_get_str(obj, "chat_url");
    if !has_cu { curl, has_cu = j_get_str(obj, "url"); }
    if has_cu { set_cap_str(m.chat_url, curl); }
    let at, has_at = j_get_str(obj, "api_type");
    set_cap_str(m.api_type, if has_at && at.len > 0 { at } else { "chat" });

    m.stream = j_get_bool(obj, "stream", if prov { prov.default_stream } else { true });
    m.tools = j_get_bool(obj, "tools", if prov { prov.default_tools } else { true });
    m.reasoning = j_get_bool(obj, "reasoning", if prov { prov.default_reasoning } else { true });
    m.vision = j_get_bool(obj, "vision", false);

    let rm, has_rm = j_get_str(obj, "reasoning_mode");
    set_cap_str(m.reasoning_mode,
                if has_rm && rm.len > 0 { rm } else if prov { prov.reasoning_mode[..] } else { "none" });
    let re, has_re = j_get_str(obj, "reasoning_effort");
    set_cap_str(m.reasoning_effort,
                if has_re && re.len > 0 { re } else if prov { prov.reasoning_effort[..] } else { "high" });
    m.preserve_reasoning_details = j_get_bool(
        obj, "preserve_reasoning_details",
        if prov { prov.preserve_reasoning_details } else { false });

    m.temperature = j_get_f64(obj, "temperature", if prov { prov.default_temperature } else { -1.0 });
    m.top_p = j_get_f64(obj, "top_p", if prov { prov.default_top_p } else { -1.0 });
    m.max_tokens = j_get_i64(obj, "max_tokens", if prov { prov.default_max_tokens } else { 4096 });

    let eb = json::member(obj, "extra_body");
    if eb && j_is_obj(eb) {
        var ebuf: u8[>..] = [];
        j_stringify(eb, ebuf, false, 0);
        m.extra_body = arena_put(eco.arena, ebuf);
    }
    set_cap_str(m.source_file, src_path);
    upsert_model(eco, m);
}

fn load_api_json(eco: Ecosystem&) {
    let path = str(eco.base_dir, "/api.json");
    var raw: u8[>..] = [];
    if !read_file(path, raw) { return; }
    var doc: json::Node[>..] = [];
    var dec: u8[>..] = [];
    let root, _ = json::parse(raw, doc, dec);
    if !j_is_obj(root) { return; }
    assert(root);
    var cur = root.first;
    while cur {
        var e = ApiEntry { .. };
        set_cap_str(e.provider_id, cur.key);
        let s, is_s = json::as_string(cur);
        if is_s {
            set_cap_str(e.api_key_raw, s);
            eco.api_keys.push(e);
        } else if j_is_obj(cur) {
            let ak, has_ak = j_get_str(cur, "api_key");
            let ev, has_ev = j_get_str(cur, "env");
            let hd, has_hd = j_get_str(cur, "header");
            let pf, has_pf = j_get_str(cur, "prefix");
            if has_ak && ak.len > 0 { set_cap_str(e.api_key_raw, ak); }
            else if has_ev && ev.len > 0 {
                var tmp: u8[>..] = [];
                format(tmp, "$", ev);
                set_cap_str(e.api_key_raw, tmp);
            }
            if has_hd { set_cap_str(e.header_override, hd); }
            if has_pf { set_cap_str(e.prefix_override, pf); }
            eco.api_keys.push(e);
        }
        cur .= cur.next;
    }
}

fn load_instructions_md(eco: Ecosystem&) {
    eco.instructions_path.clear();
    format(eco.instructions_path, eco.base_dir, "/instructions/instructions.md");
    var raw: u8[>..] = [];
    if read_file(eco.instructions_path, raw) {
        while raw.len > 0 {
            let c = raw[raw.len - 1];
            if c == '\n' || c == '\r' || c == ' ' || c == '\t' { raw.pop(); }
            else { break; }
        }
        if raw.len > 0 { eco.default_instructions.append(raw); }
    }
}

fn ecosystem_load(eco: Ecosystem&, base_dir: const u8[:]) -> bool {
    var bdir: u8[>..] = [];
    if base_dir.len > 0 { bdir.append(base_dir); }
    else if eco.base_dir.len > 0 { bdir.append(eco.base_dir); }
    else { default_base_dir(bdir); }

    ecosystem_init(eco, bdir);
    ecosystem_ensure_defaults(bdir);

    load_instructions_md(eco);
    load_api_json(eco);

    let pdir = str(eco.base_dir, "/providers");
    var pnames: u8[>..] = [];
    if list_dir(pdir, pnames) {
        each_split(pnames, '\n') { fname =>
            if fname.len > 5 && ends_with(fname, ".json") {
                let full = str(pdir, "/", fname);
                var raw: u8[>..] = [];
                if read_file(full, raw) {
                    var doc: json::Node[>..] = [];
                    var dec: u8[>..] = [];
                    let root, _ = json::parse(raw, doc, dec);
                    if root {
                        if j_is_obj(root) {
                            let arr = json::member(root, "providers");
                            if j_is_array(arr) {
                                assert(arr);
                                var cur = arr.first;
                                while cur {
                                    parse_provider_obj(eco, cur, full);
                                    cur .= cur.next;
                                }
                            } else {
                                parse_provider_obj(eco, root, full);
                            }
                        } else if j_is_array(root) {
                            var cur = root.first;
                            while cur {
                                parse_provider_obj(eco, cur, full);
                                cur .= cur.next;
                            }
                        }
                    }
                }
            }
        };
    }

    let mdir = str(eco.base_dir, "/models");
    var mnames: u8[>..] = [];
    if list_dir(mdir, mnames) {
        each_split(mnames, '\n') { fname =>
            if fname.len > 5 && ends_with(fname, ".json") {
                let full = str(mdir, "/", fname);
                var raw: u8[>..] = [];
                if read_file(full, raw) {
                    var doc: json::Node[>..] = [];
                    var dec: u8[>..] = [];
                    let root, _ = json::parse(raw, doc, dec);
                    if root {
                        if j_is_obj(root) {
                            let fp, _ = j_get_str(root, "provider");
                            let arr = json::member(root, "models");
                            if j_is_array(arr) {
                                assert(arr);
                                var cur = arr.first;
                                while cur {
                                    parse_model_obj(eco, cur, fp, full);
                                    cur .= cur.next;
                                }
                            } else {
                                parse_model_obj(eco, root, fp, full);
                            }
                        } else if j_is_array(root) {
                            var cur = root.first;
                            while cur {
                                parse_model_obj(eco, cur, "", full);
                                cur .= cur.next;
                            }
                        }
                    }
                }
            }
        };
    }

    eco.config_sig = hash_stat_sig(eco.base_dir);
    return true;
}

fn ecosystem_reload_if_changed(eco: Ecosystem&) -> bool {
    if eco.base_dir.len == 0 { return false; }
    let cur = hash_stat_sig(eco.base_dir);
    if cur != eco.config_sig {
        let bdir = str(eco.base_dir);
        return ecosystem_load(eco, bdir);
    }
    return false;
}

fn ecosystem_find_model(eco: Ecosystem&, query: const u8[:], hint_provider: const u8[:]) -> ModelCfg? {
    if query.len == 0 { return null; }
    let colon = find(query, ":");
    let has_valid_prov = colon > 0 && ecosystem_find_provider(eco, query[..colon]) != null;
    let req_prov = if has_valid_prov { query[..colon] } else { query[..0] };
    let model_q = if has_valid_prov { query[colon + 1..] } else { query };

    for pass in 2 {
        for &m in eco.models {
            if has_valid_prov && strcasecmp_ascii(m.provider_id, req_prov) != 0 { continue; }
            if !has_valid_prov && pass == 0 && hint_provider.len > 0 &&
               strcasecmp_ascii(m.provider_id, hint_provider) != 0 {
                continue;
            }
            if m.id == model_q || (m.alias.len > 0 && strcasecmp_ascii(m.alias, model_q) == 0) {
                return m;
            }
        }
    }
    for pass in 2 {
        for &m in eco.models {
            if has_valid_prov && strcasecmp_ascii(m.provider_id, req_prov) != 0 { continue; }
            if !has_valid_prov && pass == 0 && hint_provider.len > 0 &&
               strcasecmp_ascii(m.provider_id, hint_provider) != 0 {
                continue;
            }
            if strcasestr_ascii(m.id, model_q) >= 0 || strcasestr_ascii(m.name, model_q) >= 0 {
                return m;
            }
        }
    }
    return null;
}

fn ecosystem_resolve_api_key(eco: Ecosystem&, provider_id: const u8[:],
                             out_key: u8[>..]&, out_header: u8[>..]&,
                             out_prefix: u8[>..]&) -> bool {
    let prov = ecosystem_find_provider(eco, provider_id);
    out_header.clear();
    out_prefix.clear();
    out_key.clear();
    if prov && prov.auth_header.len > 0 { out_header.append(prov.auth_header); }
    else { out_header.append("Authorization"); }
    if prov { out_prefix.append(prov.auth_prefix); }
    else { out_prefix.append("Bearer "); }

    for e in eco.api_keys {
        if strcasecmp_ascii(e.provider_id, provider_id) == 0 {
            if e.header_override.len > 0 {
                out_header.clear();
                out_header.append(e.header_override);
            }
            if e.prefix_override.len > 0 {
                out_prefix.clear();
                out_prefix.append(e.prefix_override);
            }
            let raw = e.api_key_raw[..];
            if raw.len > 0 && raw[0] == '$' {
                return env(raw[1..], out_key) && out_key.len > 0;
            }
            if starts_with(raw, "env:") {
                return env(raw[4..], out_key) && out_key.len > 0;
            }
            if raw.len > 0 {
                out_key.append(raw);
                return true;
            }
            return false;
        }
    }
    if prov && prov.env_key.len > 0 {
        return env(prov.env_key, out_key) && out_key.len > 0;
    }
    return false;
}

fn ecosystem_provider_has_auth(eco: Ecosystem&, provider_id: const u8[:]) -> bool {
    if provider_id.len == 0 { return false; }
    var k: u8[>..] = [];
    var h: u8[>..] = [];
    var pf: u8[>..] = [];
    if ecosystem_resolve_api_key(eco, provider_id, k, h, pf) { return true; }
    let prov = ecosystem_find_provider(eco, provider_id);
    if prov && prov.env_key.len == 0 {
        for e in eco.api_keys {
            if strcasecmp_ascii(e.provider_id, provider_id) == 0 {
                let raw = e.api_key_raw[..];
                if (raw.len > 0 && raw[0] == '$') || starts_with(raw, "env:") { return false; }
                return true;
            }
        }
        return true;
    }
    return false;
}

fn append_model_json_obj(eco: Ecosystem&, b: u8[>..]&, m: ModelCfg&) {
    let indent_str = "    ";
    format(b, indent_str, "{\n", indent_str, "  \"id\": ");
    json::format_string(b, m.id);
    format(b, ",\n", indent_str, "  \"name\": ");
    json::format_string(b, if m.name.len > 0 { m.name[..] } else { m.id[..] });
    if m.alias.len > 0 {
        format(b, ",\n", indent_str, "  \"alias\": ");
        json::format_string(b, m.alias);
    }
    if m.chat_url.len > 0 {
        format(b, ",\n", indent_str, "  \"chat_url\": ");
        json::format_string(b, m.chat_url);
    }
    if m.api_type.len > 0 && m.api_type != "chat" {
        format(b, ",\n", indent_str, "  \"api_type\": ");
        json::format_string(b, m.api_type);
    }
    format(b, ",\n", indent_str, "  \"stream\": ", if m.stream { "true" } else { "false" });
    format(b, ",\n", indent_str, "  \"tools\": ", if m.tools { "true" } else { "false" });
    format(b, ",\n", indent_str, "  \"reasoning\": ", if m.reasoning { "true" } else { "false" });
    format(b, ",\n", indent_str, "  \"vision\": ", if m.vision { "true" } else { "false" });
    if m.reasoning_mode.len > 0 && m.reasoning_mode != "none" {
        format(b, ",\n", indent_str, "  \"reasoning_mode\": ");
        json::format_string(b, m.reasoning_mode);
        if m.reasoning_mode == "reasoning_effort" && m.reasoning_effort.len > 0 {
            format(b, ",\n", indent_str, "  \"reasoning_effort\": ");
            json::format_string(b, m.reasoning_effort);
        }
    }
    if m.preserve_reasoning_details {
        format(b, ",\n", indent_str, "  \"preserve_reasoning_details\": true");
    }
    if m.temperature >= 0.0 {
        format(b, ",\n", indent_str, "  \"temperature\": ");
        format_f64_2(b, m.temperature);
    }
    if m.top_p >= 0.0 {
        format(b, ",\n", indent_str, "  \"top_p\": ");
        format_f64_2(b, m.top_p);
    }
    if m.max_tokens > 0 {
        format(b, ",\n", indent_str, "  \"max_tokens\": ", m.max_tokens);
    }
    if m.extra_body.len > 0 {
        format(b, ",\n", indent_str, "  \"extra_body\": ", arena_get(eco.arena, m.extra_body));
    }
    format(b, "\n", indent_str, "}");
}

fn ecosystem_save_model(eco: Ecosystem&, m_in: ModelCfg&, target_file: const u8[:]) -> bool {
    if m_in.id.len == 0 || m_in.provider_id.len == 0 { return false; }
    var path: u8[>..] = [];
    if target_file.len > 0 { path.append(target_file); }
    else if m_in.source_file.len > 0 { path.append(m_in.source_file); }
    else { format(path, eco.base_dir, "/models/", m_in.provider_id, ".json"); }

    var mcopy = m_in;
    mcopy.from_live_api = false;
    set_cap_str(mcopy.source_file, path);
    upsert_model(eco, mcopy);

    var out: u8[>..] = [];
    out.append("{\n  \"provider\": ");
    json::format_string(out, m_in.provider_id);
    out.append(",\n  \"models\": [\n");
    var first = true;
    for &it in eco.models {
        if it.from_live_api { continue; }
        if it.source_file != path { continue; }
        if !first { out.append(",\n"); }
        first = false;
        append_model_json_obj(eco, out, it);
    }
    out.append("\n  ]\n}\n");
    let ok = write_file_atomic(path, out);
    eco.config_sig = hash_stat_sig(eco.base_dir);
    return ok;
}

fn ecosystem_save_provider(eco: Ecosystem&, p: ProviderCfg&) -> bool {
    if p.id.len == 0 { return false; }
    let path = str(eco.base_dir, "/providers/", p.id, ".json");
    var out: u8[>..] = [];
    out.append("{\n  \"id\": ");
    json::format_string(out, p.id);
    out.append(",\n  \"name\": ");
    json::format_string(out, if p.name.len > 0 { p.name[..] } else { p.id[..] });
    out.append(",\n  \"chat_url\": ");
    json::format_string(out, p.chat_url);
    if p.models_url.len > 0 {
        out.append(",\n  \"models_url\": ");
        json::format_string(out, p.models_url);
    }
    if p.env_key.len > 0 {
        out.append(",\n  \"env_key\": ");
        json::format_string(out, p.env_key);
    }
    out.append(",\n  \"auth_header\": ");
    json::format_string(out, if p.auth_header.len > 0 { p.auth_header[..] } else { "Authorization" });
    out.append(",\n  \"auth_prefix\": ");
    json::format_string(out, p.auth_prefix);
    out.append(",\n  \"reasoning_mode\": ");
    json::format_string(out, if p.reasoning_mode.len > 0 { p.reasoning_mode[..] } else { "none" });
    if p.reasoning_effort.len > 0 {
        out.append(",\n  \"reasoning_effort\": ");
        json::format_string(out, p.reasoning_effort);
    }
    format(out, ",\n  \"preserve_reasoning_details\": ",
           if p.preserve_reasoning_details { "true" } else { "false" });
    format(out, ",\n  \"stream\": ", if p.default_stream { "true" } else { "false" });
    format(out, ",\n  \"tools\": ", if p.default_tools { "true" } else { "false" });
    format(out, ",\n  \"reasoning\": ", if p.default_reasoning { "true" } else { "false" });
    if p.default_temperature >= 0.0 {
        out.append(",\n  \"temperature\": ");
        format_f64_2(out, p.default_temperature);
    }
    if p.default_top_p >= 0.0 {
        out.append(",\n  \"top_p\": ");
        format_f64_2(out, p.default_top_p);
    }
    if p.default_max_tokens > 0 {
        format(out, ",\n  \"max_tokens\": ", p.default_max_tokens);
    }
    out.append("\n}\n");
    let ok = write_file_atomic(path, out);
    if ok {
        var pcopy = p;
        set_cap_str(pcopy.source_file, path);
        upsert_provider(eco, pcopy);
        eco.config_sig = hash_stat_sig(eco.base_dir);
    }
    return ok;
}

fn ecosystem_set_api_key(eco: Ecosystem&, provider_id: const u8[:], key_or_env: const u8[:]) -> bool {
    if provider_id.len == 0 { return false; }
    var updated = false;
    for &e in eco.api_keys {
        if strcasecmp_ascii(e.provider_id, provider_id) == 0 {
            set_cap_str(e.api_key_raw, key_or_env);
            updated = true;
            break;
        }
    }
    if !updated {
        var e = ApiEntry { .. };
        set_cap_str(e.provider_id, provider_id);
        set_cap_str(e.api_key_raw, key_or_env);
        eco.api_keys.push(e);
    }

    let path = str(eco.base_dir, "/api.json");
    var out: u8[>..] = [];
    out.append("{\n");
    for e, i in eco.api_keys {
        if i > 0 { out.append(",\n"); }
        out.append("  ");
        json::format_string(out, e.provider_id);
        out.append(": ");
        json::format_string(out, e.api_key_raw);
    }
    out.append("\n}\n");
    let ok = write_file_atomic(path, out);
    eco.config_sig = hash_stat_sig(eco.base_dir);
    return ok;
}
