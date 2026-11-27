#define _POSIX_C_SOURCE 200809L
#include "nya_tui.h"
#include "nya_buf.h"
#include "nya_config.h"
#include "nya_provider.h"
#include "nya_store.h"
#include "nya_tools.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define P_RESET    "\033[0m"
#define P_BOLD     "\033[1m"
#define P_HOT      "\033[38;2;255;105;180m"
#define P_BERRY    "\033[38;2;255;46;147m"
#define P_LAVENDER "\033[38;2;216;166;255m"
#define P_MINT     "\033[38;2;134;239;194m"
#define P_PEACH    "\033[38;2;255;184;140m"
#define P_CORAL    "\033[38;2;255;92;122m"
#define P_MAUVE    "\033[38;2;148;108;134m"
#define P_GREY     "\033[2m\033[38;2;120;108;116m"

#define PCOL(app, s) ((app)->no_color ? "" : (s))

typedef struct {
    nya_app_state *app;
    int in_reasoning;
    int in_content;
} plain_stream_ctx;

static void plain_on_delta(nya_delta_kind kind, const char *text, void *userdata) {
    plain_stream_ctx *pc = (plain_stream_ctx *)userdata;
    if (kind == NYA_DELTA_REASONING) {
        if (!pc->app->show_reasoning) return;
        if (!pc->in_reasoning) {
            printf("%s[reasoning]%s ", PCOL(pc->app, P_LAVENDER), PCOL(pc->app, P_RESET));
            pc->in_reasoning = 1;
        }
        printf("%s%s%s", PCOL(pc->app, P_LAVENDER), text, PCOL(pc->app, P_RESET));
    } else if (kind == NYA_DELTA_CONTENT) {
        if (pc->in_reasoning && !pc->in_content) printf("\n");
        if (!pc->in_content) {
            printf("%s◈ %s · %s:%s\n",
                   PCOL(pc->app, P_BOLD P_BERRY),
                   pc->app->provider_id, pc->app->model, PCOL(pc->app, P_RESET));
            pc->in_content = 1;
        }
        fputs(text, stdout);
    }
    fflush(stdout);
}

static int plain_confirm_tool(const char *tool_name, const char *summary, void *userdata) {
    plain_stream_ctx *pc = (plain_stream_ctx *)userdata;
    printf("\n%s⚙ Approve %s?%s %s [y/N]: ",
           PCOL(pc->app, P_PEACH), tool_name, PCOL(pc->app, P_RESET), summary);
    fflush(stdout);
    char ans[32] = {0};
    if (!fgets(ans, sizeof(ans), stdin)) return 0;
    return (ans[0] == 'y' || ans[0] == 'Y');
}

static void plain_tool_event(const char *kind, const char *tool_name, const char *detail,
                             void *userdata) {
    plain_stream_ctx *pc = (plain_stream_ctx *)userdata;
    if (strcmp(kind, "call") == 0) {
        printf("\n%s⚙ call %s%s %s%.100s%s\n",
               PCOL(pc->app, P_PEACH), tool_name, PCOL(pc->app, P_RESET),
               PCOL(pc->app, P_MAUVE), detail ? detail : "", PCOL(pc->app, P_RESET));
    } else {
        printf("%s✓ %s done%s\n",
               PCOL(pc->app, P_MINT), tool_name, PCOL(pc->app, P_RESET));
        pc->in_reasoning = 0;
        pc->in_content = 0;
    }
    fflush(stdout);
}

static const char *first_model_for_prov(const nya_ecosystem *eco, const char *prov_id) {
    for (size_t i = 0; i < eco->model_count; i++) {
        if (nya_strcasecmp(eco->models[i].provider_id, prov_id) == 0) return eco->models[i].id;
    }
    return NULL;
}

static void print_models_plain(const nya_app_state *app) {
    printf("%s✿ nyaswarm Model Catalog (%zu models from %s/models/*.json)%s\n",
           PCOL(app, P_BOLD P_HOT), app->eco->model_count, app->base_dir, PCOL(app, P_RESET));
    for (size_t i = 0; i < app->eco->model_count; i++) {
        const nya_model_cfg *m = &app->eco->models[i];
        int has_auth = nya_ecosystem_provider_has_auth(app->eco, m->provider_id);
        int active = (nya_strcasecmp(m->provider_id, app->provider_id) == 0 &&
                      strcmp(m->id, app->model) == 0);
        printf("  %s%s %-11s %-34s [%s%s%s%s] %s%s%s\n",
               has_auth ? "" : PCOL(app, P_GREY),
               active ? "●" : (has_auth ? " " : "×"),
               m->provider_id,
               m->id,
               m->stream ? "S" : "-",
               m->tools ? "T" : "-",
               m->reasoning ? "R" : "-",
               m->vision ? "V" : "-",
               has_auth ? PCOL(app, P_MAUVE) : "",
               has_auth ? (m->chat_url[0] ? m->chat_url : m->alias) : "[no token]",
               PCOL(app, P_RESET));
    }
}

static void print_config_plain(const nya_app_state *app) {
    printf("%s◈ Ecosystem Config (%s)%s\n", PCOL(app, P_BOLD P_HOT), app->base_dir, PCOL(app, P_RESET));
    printf("Manual (STE): %s/MANUAL.md\n", app->base_dir);
    printf("Instructions: %s (%zu chars)\n",
           app->eco->instructions_path,
           app->eco->default_instructions ? strlen(app->eco->default_instructions) : 0);
    printf("Providers (%zu):\n", app->eco->provider_count);
    for (size_t i = 0; i < app->eco->provider_count; i++) {
        const nya_provider_cfg *p = &app->eco->providers[i];
        const char *k = nya_ecosystem_resolve_api_key(app->eco, p->id, NULL, NULL);
        printf("  %-11s key=%-7s mode=%-17s %s\n",
               p->id, k ? "SET" : "MISSING", p->reasoning_mode, p->chat_url);
    }
    print_models_plain(app);
}

static void print_sessions_plain(const nya_app_state *app) {
    nya_session_info *list = NULL;
    size_t count = 0;
    nya_session_list(app->base_dir, &list, &count);
    printf("%s✿ Saved Sessions (%zu)%s\n", PCOL(app, P_BOLD P_HOT), count, PCOL(app, P_RESET));
    for (size_t i = 0; i < count; i++) {
        printf("  %-18s %3zu msgs %6zu B  %-10s %-30s %.32s\n",
               list[i].session_id, list[i].msg_count, list[i].file_bytes,
               list[i].last_provider, list[i].last_model, list[i].preview);
    }
    nya_session_list_free(list);
}

static void print_context_plain(const nya_app_state *app, int raw_mode) {
    printf("%s◈ Context File:%s %s (%zu msgs, %zu bytes)\n",
           PCOL(app, P_BOLD P_HOT), PCOL(app, P_RESET),
           app->session->jsonl_path, app->session->msg_count, app->session->file_bytes);
    if (raw_mode) {
        char *raw = NULL;
        size_t len = 0;
        if (nya_load_file(app->session->jsonl_path, &raw, &len) == 0 && raw) {
            fputs(raw, stdout);
            free(raw);
        }
        return;
    }
    for (size_t i = 0; i < app->session->msg_count; i++) {
        const nya_msg *m = &app->session->msgs[i];
        printf("  #%d [%s] (%s/%s): %.120s\n",
               m->id, nya_role_str(m->role),
               m->provider ? m->provider : "-",
               m->model ? m->model : "-",
               m->content ? m->content : "");
    }
}

static int run_single_prompt_plain(nya_app_state *app, const char *prompt) {
    int reloaded = 0;
    if (nya_ecosystem_reload_if_changed(app->eco, &reloaded) == 0 && reloaded &&
        !app->system_overridden) {
        nya_session_set_system_prompt(app->session, app->eco->default_instructions);
    }

    nya_msg umsg;
    memset(&umsg, 0, sizeof(umsg));
    umsg.role = NYA_ROLE_USER;
    umsg.provider = "user";
    umsg.model = "local";
    umsg.content = (char *)prompt;
    if (app->attached_image[0]) {
        umsg.image_path = app->attached_image;
        umsg.image_mime = (char *)nya_guess_image_mime(app->attached_image);
    }
    nya_session_add_msg(app->session, &umsg);
    app->attached_image[0] = '\0';

    plain_stream_ctx pc = { .app = app, .in_reasoning = 0, .in_content = 0 };
    nya_chat_opts opts = {
        .stream = app->stream,
        .reasoning = app->reasoning_enabled,
        .tools_enabled = app->tools_enabled,
        .temperature = -1.0,
        .max_tokens = 0,
        .tools_schema_json = NULL,
        .on_delta = plain_on_delta,
        .on_cancel_poll = NULL,
        .userdata = &pc
    };
    char err[512];
    int rc = nya_agent_run_turn(app->eco, app->session, app->provider_id, app->model, &opts,
                                app->auto_approve, plain_confirm_tool, plain_tool_event,
                                err, sizeof(err));
    if (pc.in_content || pc.in_reasoning) printf("\n");
    if (rc != 0) {
        fprintf(stderr, "%serror:%s %s\n", PCOL(app, P_CORAL), PCOL(app, P_RESET), err);
        return 1;
    }
    if (!pc.in_content && app->session->msg_count > 0) {
        const nya_msg *last = &app->session->msgs[app->session->msg_count - 1];
        if (last->reasoning && last->reasoning[0] && app->show_reasoning) {
            printf("%s[reasoning]%s %s\n",
                   PCOL(app, P_LAVENDER), PCOL(app, P_RESET), last->reasoning);
        }
        printf("%s◈ %s · %s:%s\n%s\n",
               PCOL(app, P_BOLD P_BERRY),
               last->provider ? last->provider : "",
               last->model ? last->model : "",
               PCOL(app, P_RESET),
               last->content ? last->content : "");
    }
    return 0;
}

static int run_plain_repl(nya_app_state *app) {
    printf("%s✿ (=^･ω･^=) nyaswarm (plain mode)%s · [%s] %s\n",
           PCOL(app, P_BOLD P_HOT), PCOL(app, P_RESET), app->provider_id, app->model);
    printf("%scfg:%s %s  |  %sctx:%s %s\n",
           PCOL(app, P_MAUVE), PCOL(app, P_RESET), app->base_dir,
           PCOL(app, P_MAUVE), PCOL(app, P_RESET), app->session->jsonl_path);

    char line[4096];
    for (;;) {
        printf("\n%snya [%s:%s] ❯%s ",
               PCOL(app, P_BOLD P_BERRY), app->provider_id, app->model, PCOL(app, P_RESET));
        fflush(stdout);
        if (!fgets(line, sizeof(line), stdin)) break;
        size_t l = strlen(line);
        while (l > 0 && (line[l - 1] == '\n' || line[l - 1] == '\r')) line[--l] = '\0';
        if (l == 0) continue;

        if (strcmp(line, "/quit") == 0 || strcmp(line, "/exit") == 0) break;
        if (strcmp(line, "/help") == 0) {
            printf("Commands: /model [id], /models [refresh], /add-model <prov> <id> [...], "
                   "/add-provider <id> <url> [...], /set-key <prov> <key>, /config, /reload, "
                   "/provider <id>, /context [raw], /sessions, /new, /export md, /attach <img>, "
                   "/swarm <q>, /stream, /tools, /reasoning, /auto, /quit\n");
            continue;
        }
        if (strcmp(line, "/reload") == 0) {
            nya_ecosystem_load(app->eco, app->base_dir);
            printf("Reloaded %zu providers, %zu models\n",
                   app->eco->provider_count, app->eco->model_count);
            continue;
        }
        if (strcmp(line, "/config") == 0) {
            nya_ecosystem_reload_if_changed(app->eco, NULL);
            print_config_plain(app);
            continue;
        }
        if (strcmp(line, "/models") == 0 || strcmp(line, "/model") == 0) {
            nya_ecosystem_reload_if_changed(app->eco, NULL);
            print_models_plain(app);
            continue;
        }
        if (strcmp(line, "/models refresh") == 0) {
            char err[256];
            if (nya_catalog_refresh_provider(app->eco, app->provider_id, err, sizeof(err)) == 0) {
                print_models_plain(app);
            } else {
                fprintf(stderr, "error: %s\n", err);
            }
            continue;
        }
        if (strncmp(line, "/model ", 7) == 0) {
            nya_ecosystem_reload_if_changed(app->eco, NULL);
            const char *q = line + 7;
            const nya_model_cfg *m = nya_ecosystem_find_model(app->eco, q, app->provider_id);
            if (m) {
                snprintf(app->provider_id, sizeof(app->provider_id), "%.63s", m->provider_id);
                snprintf(app->model, sizeof(app->model), "%.127s", m->id);
            } else {
                snprintf(app->model, sizeof(app->model), "%.127s", q);
            }
            nya_session_record_switch(app->session, app->provider_id, app->model);
            printf("Switched to [%s] %s\n", app->provider_id, app->model);
            continue;
        }
        if (strncmp(line, "/provider ", 10) == 0) {
            nya_ecosystem_reload_if_changed(app->eco, NULL);
            const nya_provider_cfg *p = nya_ecosystem_find_provider(app->eco, line + 10);
            if (p) {
                snprintf(app->provider_id, sizeof(app->provider_id), "%.63s", p->id);
                const char *fm = first_model_for_prov(app->eco, p->id);
                if (fm) snprintf(app->model, sizeof(app->model), "%.127s", fm);
                nya_session_record_switch(app->session, app->provider_id, app->model);
                printf("Switched to [%s] %s\n", app->provider_id, app->model);
            } else {
                printf("Unknown provider '%s'\n", line + 10);
            }
            continue;
        }
        if (strncmp(line, "/set-key ", 9) == 0) {
            char *sp = strchr(line + 9, ' ');
            if (sp) {
                *sp++ = '\0';
                while (*sp == ' ') sp++;
                if (nya_ecosystem_set_api_key(app->eco, line + 9, sp) == 0) {
                    printf("Updated %s/api.json for %s\n", app->base_dir, line + 9);
                }
            }
            continue;
        }
        if (strcmp(line, "/context") == 0) { print_context_plain(app, 0); continue; }
        if (strcmp(line, "/context raw") == 0) { print_context_plain(app, 1); continue; }
        if (strcmp(line, "/sessions") == 0) { print_sessions_plain(app); continue; }
        if (strcmp(line, "/export md") == 0 || strcmp(line, "/export") == 0) {
            if (nya_session_export_md(app->session, NULL) == 0) {
                printf("Exported: %s\n", app->session->md_path);
            }
            continue;
        }
        if (strcmp(line, "/new") == 0 || strcmp(line, "/clear") == 0) {
            nya_session_new(app->session, app->base_dir, NULL,
                            app->provider_id, app->model, app->session->system_prompt);
            printf("New session: %s\n", app->session->jsonl_path);
            continue;
        }
        if (strncmp(line, "/attach ", 8) == 0) {
            snprintf(app->attached_image, sizeof(app->attached_image), "%.511s", line + 8);
            printf("Attached: %s\n", app->attached_image);
            continue;
        }
        if (strcmp(line, "/stream") == 0) { app->stream = !app->stream; continue; }
        if (strcmp(line, "/tools") == 0) { app->tools_enabled = !app->tools_enabled; continue; }
        if (strcmp(line, "/reasoning") == 0) {
            app->reasoning_enabled = !app->reasoning_enabled;
            app->show_reasoning = app->reasoning_enabled;
            continue;
        }
        if (strcmp(line, "/auto") == 0) { app->auto_approve = !app->auto_approve; continue; }
        if (strncmp(line, "/swarm ", 7) == 0) {
            char saved_p[64], saved_m[128];
            snprintf(saved_p, sizeof(saved_p), "%.63s", app->provider_id);
            snprintf(saved_m, sizeof(saved_m), "%.127s", app->model);
            for (size_t p = 0; p < app->eco->provider_count; p++) {
                const nya_provider_cfg *pc = &app->eco->providers[p];
                const char *fm = (nya_strcasecmp(pc->id, saved_p) == 0)
                                     ? saved_m
                                     : first_model_for_prov(app->eco, pc->id);
                if (!fm) continue;
                if (!nya_ecosystem_resolve_api_key(app->eco, pc->id, NULL, NULL) && pc->env_key[0]) {
                    continue;
                }
                snprintf(app->provider_id, sizeof(app->provider_id), "%.63s", pc->id);
                snprintf(app->model, sizeof(app->model), "%.127s", fm);
                run_single_prompt_plain(app, line + 7);
            }
            snprintf(app->provider_id, sizeof(app->provider_id), "%.63s", saved_p);
            snprintf(app->model, sizeof(app->model), "%.127s", saved_m);
            continue;
        }

        run_single_prompt_plain(app, line);
    }
    return 0;
}

static void print_usage(void) {
    printf(
        "nyaswarm — dependency-less C11 pink agentic CLI harness (JSON-driven ecosystem)\n"
        "Usage: nyaswarm [options]\n\n"
        "Options:\n"
        "  --base-dir <dir>    Base config/session folder (default: ~/.nyaswarm)\n"
        "  --provider <id>     Provider ID from ~/.nyaswarm/providers/*.json\n"
        "  --model <id|alias>  Model ID, alias, or provider:model\n"
        "  --session <id|path> Resume existing ~/.nyaswarm/sessions/<id>.jsonl\n"
        "  --prompt <text>     Single-shot prompt mode (non-interactive)\n"
        "  --image <path>      Attach image file for multimodal prompt\n"
        "  --plain             Run plain line-mode REPL instead of full-screen pink TUI\n"
        "  --no-stream         Disable SSE token streaming\n"
        "  --no-tools          Disable agentic workspace tool calling\n"
        "  --no-reasoning      Disable reasoning / reasoning_effort parameters\n"
        "  --auto-approve      Auto-approve write_file and run_shell tools\n"
        "  --no-color          Disable ANSI TrueColor styling\n"
        "  --reset-defaults    Write default providers, models, and MANUAL.md into base dir\n"
        "  --list-models       Print loaded models from ~/.nyaswarm/models/*.json\n"
        "  --config            Print loaded providers, api.json status, and models\n"
        "  --sessions          List saved transparent JSONL sessions and exit\n"
        "  --help              Show this help\n"
    );
}

int main(int argc, char **argv) {
    char default_dir[512];
    nya_default_base_dir(default_dir, sizeof(default_dir));
    const char *base_dir = default_dir;
    const char *req_provider = NULL;
    const char *req_model = NULL;
    const char *resume_sess = NULL;
    const char *single_prompt = NULL;
    const char *attach_img = NULL;
    int plain_mode = 0;
    int list_models = 0;
    int show_config = 0;
    int list_sessions = 0;
    int reset_defaults = 0;
    int opt_stream = 1;
    int opt_tools = 1;
    int opt_reasoning = 1;
    int opt_auto = 0;
    int opt_nocolor = (getenv("NO_COLOR") != NULL);

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
            print_usage();
            return 0;
        } else if (strcmp(argv[i], "--base-dir") == 0 && i + 1 < argc) {
            base_dir = argv[++i];
        } else if (strcmp(argv[i], "--provider") == 0 && i + 1 < argc) {
            req_provider = argv[++i];
        } else if (strcmp(argv[i], "--model") == 0 && i + 1 < argc) {
            req_model = argv[++i];
        } else if (strcmp(argv[i], "--session") == 0 && i + 1 < argc) {
            resume_sess = argv[++i];
        } else if (strcmp(argv[i], "--prompt") == 0 && i + 1 < argc) {
            single_prompt = argv[++i];
        } else if (strcmp(argv[i], "--image") == 0 && i + 1 < argc) {
            attach_img = argv[++i];
        } else if (strcmp(argv[i], "--plain") == 0) {
            plain_mode = 1;
        } else if (strcmp(argv[i], "--no-stream") == 0) {
            opt_stream = 0;
        } else if (strcmp(argv[i], "--no-tools") == 0) {
            opt_tools = 0;
        } else if (strcmp(argv[i], "--no-reasoning") == 0) {
            opt_reasoning = 0;
        } else if (strcmp(argv[i], "--auto-approve") == 0) {
            opt_auto = 1;
        } else if (strcmp(argv[i], "--no-color") == 0) {
            opt_nocolor = 1;
        } else if (strcmp(argv[i], "--reset-defaults") == 0) {
            reset_defaults = 1;
        } else if (strcmp(argv[i], "--list-models") == 0) {
            list_models = 1;
        } else if (strcmp(argv[i], "--config") == 0) {
            show_config = 1;
        } else if (strcmp(argv[i], "--sessions") == 0) {
            list_sessions = 1;
        } else {
            fprintf(stderr, "Unknown argument: %s (try --help)\n", argv[i]);
            return 1;
        }
    }

    char base_env[768];
    snprintf(base_env, sizeof(base_env), "%s/.env", base_dir);
    nya_load_env_file(base_env);
    nya_load_env_file(".env");

    if (reset_defaults) {
        nya_ecosystem_write_defaults(base_dir, 1);
    }

    nya_ecosystem eco;
    nya_ecosystem_init(&eco, base_dir);
    nya_ecosystem_load(&eco, base_dir);

    nya_session session;
    nya_session_init(&session, base_dir);

    nya_app_state app;
    memset(&app, 0, sizeof(app));
    app.session = &session;
    app.eco = &eco;
    app.base_dir = base_dir;
    app.stream = opt_stream;
    app.tools_enabled = opt_tools;
    app.reasoning_enabled = opt_reasoning;
    app.show_reasoning = opt_reasoning;
    app.auto_approve = opt_auto;
    app.no_color = opt_nocolor;
    if (attach_img) snprintf(app.attached_image, sizeof(app.attached_image), "%.511s", attach_img);

    if (eco.model_count > 0) {
        size_t pick = 0;
        for (size_t i = 0; i < eco.model_count; i++) {
            if (nya_ecosystem_provider_has_auth(&eco, eco.models[i].provider_id)) {
                pick = i;
                break;
            }
        }
        snprintf(app.provider_id, sizeof(app.provider_id), "%.63s", eco.models[pick].provider_id);
        snprintf(app.model, sizeof(app.model), "%.127s", eco.models[pick].id);
    } else if (eco.provider_count > 0) {
        snprintf(app.provider_id, sizeof(app.provider_id), "%.63s", eco.providers[0].id);
        snprintf(app.model, sizeof(app.model), "default");
    } else {
        snprintf(app.provider_id, sizeof(app.provider_id), "openrouter");
        snprintf(app.model, sizeof(app.model), "deepseek/deepseek-v4.1-flash-1017");
    }

    if (req_provider) {
        const nya_provider_cfg *p = nya_ecosystem_find_provider(&eco, req_provider);
        if (!p) {
            fprintf(stderr, "Unknown provider '%s' in %s/providers/\n", req_provider, base_dir);
            nya_ecosystem_free(&eco);
            nya_session_free(&session);
            return 1;
        }
        snprintf(app.provider_id, sizeof(app.provider_id), "%.63s", p->id);
        const char *fm = first_model_for_prov(&eco, p->id);
        if (fm) snprintf(app.model, sizeof(app.model), "%.127s", fm);
    }

    if (req_model) {
        const nya_model_cfg *m = nya_ecosystem_find_model(&eco, req_model, app.provider_id);
        if (m) {
            snprintf(app.provider_id, sizeof(app.provider_id), "%.63s", m->provider_id);
            snprintf(app.model, sizeof(app.model), "%.127s", m->id);
        } else {
            snprintf(app.model, sizeof(app.model), "%.127s", req_model);
        }
    }

    if (show_config) {
        print_config_plain(&app);
        nya_ecosystem_free(&eco);
        nya_session_free(&session);
        return 0;
    }
    if (list_models) {
        print_models_plain(&app);
        nya_ecosystem_free(&eco);
        nya_session_free(&session);
        return 0;
    }
    if (list_sessions) {
        print_sessions_plain(&app);
        nya_ecosystem_free(&eco);
        nya_session_free(&session);
        return 0;
    }

    if (resume_sess) {
        if (nya_session_load(&session, base_dir, resume_sess) != 0) {
            fprintf(stderr, "Failed to load session: %s\n", resume_sess);
            nya_ecosystem_free(&eco);
            nya_session_free(&session);
            return 1;
        }
        if (!req_provider && session.active_provider[0]) {
            snprintf(app.provider_id, sizeof(app.provider_id), "%.63s", session.active_provider);
        }
        if (!req_model && session.active_model[0]) {
            snprintf(app.model, sizeof(app.model), "%.127s", session.active_model);
        }
    } else {
        if (nya_session_new(&session, base_dir, NULL,
                            app.provider_id, app.model, eco.default_instructions) != 0) {
            fprintf(stderr, "Failed to initialize session storage in %s\n", base_dir);
            nya_ecosystem_free(&eco);
            nya_session_free(&session);
            return 1;
        }
    }

    int rc = 0;
    if (single_prompt) {
        rc = run_single_prompt_plain(&app, single_prompt);
    } else if (plain_mode || !isatty(STDIN_FILENO) || !isatty(STDOUT_FILENO)) {
        rc = run_plain_repl(&app);
    } else {
        rc = nya_tui_run(&app);
    }

    if (!single_prompt) {
        printf("\n%s✿ nyaswarm context saved transparently at:%s %s (%zu msgs, %zu bytes)\n",
               PCOL(&app, P_HOT), PCOL(&app, P_RESET),
               session.jsonl_path, session.msg_count, session.file_bytes);
    }

    nya_ecosystem_free(&eco);
    nya_session_free(&session);
    return rc;
}
