# nyaswarm

A dependency-less ISO C11 + POSIX agentic CLI harness with a Sakura-Berry **pink** TrueColor TUI, a **hot-reloadable JSON provider/model ecosystem** stored in `~/.nyaswarm/`, mouse wheel chat scrolling, and **transparent** append-only JSONL context storage.

Seeded by default with all providers and models from `.agents/default_provider_models/` and `legacy/`:
- **OpenRouter**: `deepseek/deepseek-v4.1-flash-1017`, `openai/gpt-6.2-astra-pro`, `xiaomi/mimo-v2.6-flash-mopd`
- **Groq**: `qwen/qwen3.8-27b`, `openai/gpt-oss-120b`, `openai/gpt-oss-20b`, `openai/gpt-oss-safeguard-20b`, `allam-2-7b`, `meta-llama/llama-prompt-guard-2-86m`, `meta-llama/llama-prompt-guard-2-22m`
- **NVIDIA NIM**: `mistralai/mistral-large-4-1t-a52b`, `z-ai/glm-5.3-flash` (`stream: false`), `moonshotai/kimi-k3.1-pro`, `poolside/laguna-xs-2.1`, `minimaxai/minimax-m3.1-flash`, `nvidia/nemotron-3.5-embed-1b` (`api_type: "embeddings"`)

---

## Zero-Dependency Design

`nyaswarm` compiles using only standard C11 + POSIX libc (`-std=c11 -D_POSIX_C_SOURCE=200809L -lm`):
- **No third-party C libraries**: No `libcurl`, no `cJSON`, no `ncurses`, no `readline`, no OpenSSL headers.
- **HTTPS Transport (`csrc/nya_http.c`)**: Spawns `curl` via `fork()` + `execvp()` + non-blocking `poll()` pipes. Credentials are passed via a `0600` temp `-K` config file (unlinked immediately) and payloads via `stdin`.
- **Custom JSON & Base64 (`csrc/nya_json.c`, `csrc/nya_buf.c`)**: Recursive-descent JSON parser/serializer, growable byte buffers, base64 encoder, and `.env` loader.
- **Dynamic Ecosystem (`csrc/nya_config.c`)**: Zero hardwired providers or models — everything lives in `~/.nyaswarm/` (overridable via `--base-dir` or `NYASWARM_HOME`) and **hot-reloads automatically** when files change on disk.

---

## `~/.nyaswarm/` Configuration Ecosystem

On first run, `nyaswarm` initializes `~/.nyaswarm/`:

```text
~/.nyaswarm/
├── MANUAL.md                   # ASD-STE100 manual for adding custom providers & models
├── api.json                    # Stores API tokens per provider_id ("token" or "$ENV_VAR")
├── instructions/
│   └── instructions.md         # Default system instructions (editable & hot-reloaded)
├── providers/                  # Provider definitions (*.json)
│   ├── openrouter.json
│   ├── groq.json
│   └── nvidia.json
├── models/                     # Model subsets per provider (*.json)
│   ├── openrouter.json
│   ├── groq.json
│   └── nvidia.json
└── sessions/                   # Append-only transparent chat context (*.jsonl, *.md)
```

Providers without a token in `~/.nyaswarm/api.json` (or their referenced env var) are **greyed out and locked** in the `/model` selector (`[no token]`) until you add a token in `api.json` or via `/set-key <provider> <token>`.

### 1. `.nyaswarm/api.json`
Maps provider IDs to either `$ENV_VAR` references or literal API keys:
```json
{
  "openrouter": "$OPENROUTER_API_KEY",
  "groq": "$GROQ_API_KEY",
  "nvidia": "$NVIDIA_API_KEY",
  "local_vllm": ""
}
```
*(An empty string `""` with no `env_key` allows unauthenticated local endpoints like Ollama/vLLM.)*

### 2. `.nyaswarm/providers/<id>.json`
Defines an endpoint and default behavior for a provider ID:
```json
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
  "extra_headers": { "X-Title": "nyaswarm" }
}
```
Supported `reasoning_mode` values: `"none"`, `"openrouter_object"`, `"reasoning_effort"`.

### 3. `.nyaswarm/models/<file>.json`
Drop any `.json` file into `.nyaswarm/models/` to register models as subsets of a provider ID, overriding endpoint links or endpoint quirks (`stream: false`, `tools: false`, `chat_url`, `extra_body`, etc.):
```json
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
      "vision": true
    },
    {
      "id": "my-legacy-endpoint-model",
      "alias": "legacy-m",
      "chat_url": "https://custom.endpoint.example/v1/chat/completions",
      "stream": false,
      "tools": false,
      "reasoning": false,
      "extra_body": { "top_k": 40 }
    }
  ]
}
```

### User-Friendly Ways to Add & Hot-Edit Models
1. **In TUI Model Picker (`/model` or `Ctrl+O`)**:
   - Press **`Ctrl+A`** to open the guided **Add Model Wizard** (writes cleanly to `.nyaswarm/models/<provider>.json` and activates).
   - Press **`Ctrl+S`** / **`Ctrl+T`** on any highlighted model row to toggle `stream` or `tools` and save back to JSON immediately.
2. **Inline Slash Commands**:
   - `/add-model <provider> <model_id> [alias=x] [url=https://...] [stream=0|1] [tools=0|1] [reasoning=0|1] [vision=0|1]`
   - `/add-provider <id> <chat_url> [env=VAR] [models_url=URL] [reasoning_mode=...]`
   - `/set-key <provider_id> <key_or_$ENV>`
   - `/config` — inspect all loaded providers, key status (`SET`/`MISSING`), endpoints, and model flags
   - `/reload` — hot-reload disk edits immediately (also happens automatically on file changes)

---

## Build & Test

```bash
make all
make test
```

Static musl build (when using `musl-gcc` or a musl host):
```bash
make clean && make test LDFLAGS="-static -lm"
```

Manual GitHub Releases for both `x86_64` `glibc` and static `musl` are defined in `.github/workflows/release.yml` (`workflow_dispatch`).

## Quick Start

```bash
# Interactive pink TUI
./build/nyaswarm

# Inspect loaded .nyaswarm config or models
./build/nyaswarm --config
./build/nyaswarm --list-models

# Single-shot multimodal prompt (NVIDIA NIM)
./build/nyaswarm --provider nvidia --model mistral --image legacy/image_1.png --prompt "Describe the image."
```

## Interactive Commands

| Command / Key | Action |
|---|---|
| `/model [id\|alias]` or `Ctrl+O` | Filterable pink Model Picker (`Ctrl+A` add, `Ctrl+S` stream, `Ctrl+T` tools, `Ctrl+R` live fetch) |
| `/add-model` / `/add-provider` / `/set-key` | Add models, custom provider endpoints, or API keys to `.nyaswarm/` |
| `/config` / `/reload` | Inspect `.nyaswarm/` config or force hot-reload |
| `/provider <id>` | Switch to any provider configured in `.nyaswarm/providers/` |
| `/context [raw]` / `/sessions` | Inspect transparent JSONL context or resume saved sessions |
| `/new` / `/fork` / `/rewind <n>` / `/export md` | Manage and export transparent session storage |
| `/attach <img>` / `/detach` | Attach PNG/JPG/WEBP image as base64 data URL for the next turn |
| `/swarm <prompt>` | Query all configured providers with available keys into shared context |
| `/stream` / `/tools` / `/reasoning` / `/auto` | Toggle global streaming, workspace tools, reasoning, or auto-approval |

## Project Segregation

All three components are cleanly isolated by directory and build system:

| Component | Directory | Build & Test | Binary |
|---|---|---|---|
| **C11 + POSIX implementation** | `include/`, `csrc/`, `tests/`, `Makefile` | `make all && make test` | `build/nyaswarm` |
| **Goose implementation** | `goose/` | `make -C goose all test` | `goose/build/nyaswarm-goose` |
| **C vs Goose benchmark suite** | `bench/` | `make -C bench run` | `bench/build/bench_c`, `bench/build/bench_goose` |

## Goose Implementation (`goose/`)

Complete feature-parity rewrite in Goose (`/usr/bin/goose`), paired with a minimal POSIX C FFI shim (`goose/nya_posix.c` via `.build` sidecars) for `termios`, `ioctl(TIOCGWINSZ)`, `poll`, `SIGWINCH`, `fork`+`execvp`+`pipe` (`curl` / `sh`), `stat`/`lstat`, `setenv`/`unsetenv`, and `mkdtemp`:

- Core modules: `goose/nya_buf.goose`, `goose/nya_json.goose`, `goose/nya_store.goose`, `goose/nya_config.goose`, `goose/nya_provider.goose`, `goose/nya_tools.goose`, `goose/nya_tui.goose`, `goose/main.goose`, `goose/goose.goose`.
- Unit tests: `goose/test_nyaswarm.goose` + `goose/run_tests.py` (6 suites, 88 assertions including mock OpenAI HTTP/SSE/embeddings and cancel checks).

```sh
GOOSE_HOME=/tmp/goose_home make -C goose all test
./goose/build/nyaswarm-goose --help
```

## Benchmarking Suite (`bench/`)

Segregated C vs Goose benchmark harness measuring build time, binary size, source LOC, in-process microkernels (`bench/bench_c.c` vs `bench/bench_goose.goose`), and end-to-end CLI / 1000-chunk SSE streaming / 3-step tool-calling workloads (`bench/run_benchmarks.py`) with strict checksum & output parity assertions.

```sh
GOOSE_HOME=/tmp/goose_home make -C bench run
# Writes bench/results.json and bench/RESULTS.md
```

Highlights from [bench/RESULTS.md](bench/RESULTS.md) (`gcc -O2` vs `goose -O2`):

- **Binary / Build**: C `166.9 KB` (`2.42 s` clean build) vs Goose `488.5 KB` (`9.78 s` clean build); non-comment LOC `6,707` C vs `6,038` Goose.
- **In-process kernels (exact checksum parity)**: Goose flat-arena JSON parse+stringify is `~11.8x` faster (`1,586.5 ns` vs `18,705.8 ns`) and session JSONL roundtrip is `~1.37x` faster (`1.64 ms` vs `2.25 ms`), while C Base64 (`47.1 us` vs `58.3 us`) and ecosystem load+lookup (`610.8 us` vs `842.2 us`) edge ahead.
- **End-to-end CLI / SSE / tool loop**: Nearly identical wall-clock latency (`2.69 ms` vs `2.74 ms` cold `--config`, `17.87 ms` vs `19.84 ms` 1000-chunk SSE stream, `28.47 ms` vs `29.65 ms` 3-step tool loop) and matching `~20-21 MB` peak RSS.
