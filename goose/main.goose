import std;
import os;
import nya_buf;
import nya_store;
import nya_config;
import nya_provider;
import nya_tools;
import nya_tui;

let P_RESET    = "\x1b[0m";
let P_BOLD     = "\x1b[1m";
let P_HOT      = "\x1b[38;2;255;105;180m";
let P_BERRY    = "\x1b[38;2;255;46;147m";
let P_LAVENDER = "\x1b[38;2;216;166;255m";
let P_MINT     = "\x1b[38;2;134;239;194m";
let P_PEACH    = "\x1b[38;2;255;184;140m";
let P_CORAL    = "\x1b[38;2;255;92;122m";
let P_MAUVE    = "\x1b[38;2;148;108;134m";
let P_GREY     = "\x1b[2m\x1b[38;2;120;108;116m";

fn pcol(app: AppState&, seq: const u8[:]) -> const u8[:] {
    return if app.no_color { "" } else { seq };
}

fn pcol2(app: AppState&, a: const u8[:], b: const u8[:]) -> u8[>..] {
    var out: u8[>..] = [];
    if !app.no_color {
        out.append(a);
        out.append(b);
    }
    return out;
}

fn first_model_for_prov(eco: Ecosystem&, prov_id: const u8[:]) -> const u8[:] {
    for &m in eco.models {
        if strcasecmp_ascii(m.provider_id, prov_id) == 0 { return m.id; }
    }
    return "";
}

fn print_models_plain(app: AppState&) {
    print(pcol2(app, P_BOLD, P_HOT), "✿ nyaswarm Model Catalog (", app.eco.models.len,
          " models from ", app.base_dir, "/models/*.json)", pcol(app, P_RESET));
    for &m in app.eco.models {
        let has_auth = ecosystem_provider_has_auth(app.eco, m.provider_id);
        let active = strcasecmp_ascii(m.provider_id, app.provider_id) == 0 && m.id == app.model;
        var line: u8[>..] = [];
        line.append("  ");
        if !has_auth { line.append(pcol(app, P_GREY)); }
        line.append(if active { "●" } else if has_auth { " " } else { "×" });
        line.push(' ');
        format_right_pad(line, m.provider_id, 11);
        line.push(' ');
        format_right_pad(line, m.id, 34);
        format(line, " [",
               if m.stream { "S" } else { "-" },
               if m.tools { "T" } else { "-" },
               if m.reasoning { "R" } else { "-" },
               if m.vision { "V" } else { "-" }, "] ");
        if has_auth {
            line.append(pcol(app, P_MAUVE));
            line.append(if m.chat_url.len > 0 { m.chat_url[..] } else { m.alias[..] });
        } else {
            line.append("[no token]");
        }
        line.append(pcol(app, P_RESET));
        print(line);
    }
}

fn print_config_plain(app: AppState&) {
    print(pcol2(app, P_BOLD, P_HOT), "◈ Ecosystem Config (", app.base_dir, ")", pcol(app, P_RESET));
    print("Manual (STE): ", app.base_dir, "/MANUAL.md");
    print("Instructions: ", app.eco.instructions_path, " (",
          app.eco.default_instructions.len, " chars)");
    print("Providers (", app.eco.providers.len, "):");
    var kbuf: u8[>..] = [];
    var hbuf: u8[>..] = [];
    var pfbuf: u8[>..] = [];
    for &p in app.eco.providers {
        let has_k = ecosystem_resolve_api_key(app.eco, p.id, kbuf, hbuf, pfbuf);
        var line: u8[>..] = [];
        line.append("  ");
        format_right_pad(line, p.id, 11);
        line.append(" key=");
        format_right_pad(line, if has_k { "SET" } else { "MISSING" }, 7);
        line.append(" mode=");
        format_right_pad(line, p.reasoning_mode, 17);
        format(line, " ", p.chat_url);
        print(line);
    }
    print_models_plain(app);
}

fn print_sessions_plain(app: AppState&) {
    let list = session_list(app.base_dir);
    print(pcol2(app, P_BOLD, P_HOT), "✿ Saved Sessions (", list.len, ")", pcol(app, P_RESET));
    for si in list {
        var line: u8[>..] = [];
        line.append("  ");
        format_right_pad(line, si.session_id, 18);
        line.push(' ');
        format_int(line, si.msg_count, 10, 3, ' ');
        line.append(" msgs ");
        format_int(line, si.file_bytes, 10, 6, ' ');
        line.append(" B  ");
        format_right_pad(line, si.last_provider, 10);
        line.push(' ');
        format_right_pad(line, si.last_model, 30);
        format(line, " ", si.preview[..min(si.preview.len, 32)]);
        print(line);
    }
}

fn print_context_plain(app: AppState&, raw_mode: bool) {
    print(pcol2(app, P_BOLD, P_HOT), "◈ Context File:", pcol(app, P_RESET), " ",
          app.session.jsonl_path, " (", app.session.msgs.len, " msgs, ",
          app.session.file_bytes, " bytes)");
    if raw_mode {
        var raw: u8[>..] = [];
        if read_file(app.session.jsonl_path, raw) {
            write_stdout(raw);
        }
        return;
    }
    for m in app.session.msgs {
        let c = arena_get(app.session.arena, m.content);
        print("  #", m.id, " [", role_str(m.role), "] (",
              if m.provider.len > 0 { m.provider[..] } else { "-" }, "/",
              if m.model.len > 0 { m.model[..] } else { "-" }, "): ",
              c[..min(c.len, 120)]);
    }
}

fn run_single_prompt_plain(app: AppState&, prompt_in: const u8[:]) -> i32 {
    var prompt: u8[>..] = [];
    prompt.append(prompt_in);
    if ecosystem_reload_if_changed(app.eco) && !app.system_overridden {
        session_set_system_prompt(app.session, app.eco.default_instructions);
    }

    let img_path = str(app.attached_image);
    let img_mime = if img_path.len > 0 { guess_image_mime(img_path) } else { "" };
    session_add_msg(app.session, Role.User, "user", "local", prompt,
                    "", "", img_path, img_mime);
    app.attached_image.clear();

    var in_reasoning = false;
    var in_content = false;

    fn on_delta(kind: DeltaKind, text: const u8[:]) {
        match kind {
            Reasoning => {
                if !app.show_reasoning { return; }
                if !in_reasoning {
                    write_stdout(str(pcol(app, P_LAVENDER), "[reasoning]", pcol(app, P_RESET), " "));
                    in_reasoning = true;
                }
                write_stdout(str(pcol(app, P_LAVENDER), text, pcol(app, P_RESET)));
                flush_stdout();
            },
            Content => {
                if in_reasoning && !in_content { write_stdout("\n"); }
                if !in_content {
                    write_stdout(str(pcol2(app, P_BOLD, P_BERRY), "◈ ", app.provider_id,
                                     " · ", app.model, ":", pcol(app, P_RESET), "\n"));
                    in_content = true;
                }
                write_stdout(text);
                flush_stdout();
            },
            Status => {},
        }
    }
    fn on_cancel() -> bool { return false; }
    fn on_confirm(tool_name: const u8[:], summary: const u8[:]) -> bool {
        write_stdout(str("\n", pcol(app, P_PEACH), "⚙ Approve ", tool_name, "?",
                         pcol(app, P_RESET), " ", summary, " [y/N]: "));
        flush_stdout();
        var ans: u8[>..] = [];
        if !read_line(ans) { return false; }
        return ans.len > 0 && (ans[0] == 'y' || ans[0] == 'Y');
    }
    fn on_event(kind: const u8[:], tool_name: const u8[:], detail: const u8[:]) {
        if kind == "call" {
            write_stdout(str("\n", pcol(app, P_PEACH), "⚙ call ", tool_name,
                             pcol(app, P_RESET), " ", pcol(app, P_MAUVE),
                             detail[..min(detail.len, 100)], pcol(app, P_RESET), "\n"));
        } else {
            write_stdout(str(pcol(app, P_MINT), "✓ ", tool_name, " done", pcol(app, P_RESET), "\n"));
            in_reasoning = false;
            in_content = false;
        }
        flush_stdout();
    }

    var opts = ChatOpts {
        stream: app.stream,
        reasoning: app.reasoning_enabled,
        tools_enabled: app.tools_enabled,
        temperature: -1.0,
        max_tokens: 0,
        tools_schema_json: ""
    };
    var err: u8[>..] = [];
    let ok = agent_run_turn(
        app.eco, app.session, app.provider_id, app.model, opts, app.auto_approve, err,
        on_delta, on_cancel, on_confirm, on_event);
    if in_content || in_reasoning { write_stdout("\n"); flush_stdout(); }
    if !ok {
        write_stderr(str(pcol(app, P_CORAL), "error:", pcol(app, P_RESET), " ", err, "\n"));
        return 1;
    }
    if !in_content && app.session.msgs.len > 0 {
        let last = app.session.msgs[app.session.msgs.len - 1];
        let lreas = arena_get(app.session.arena, last.reasoning);
        if lreas.len > 0 && app.show_reasoning {
            print(pcol(app, P_LAVENDER), "[reasoning]", pcol(app, P_RESET), " ", lreas);
        }
        let lcon = arena_get(app.session.arena, last.content);
        print(pcol2(app, P_BOLD, P_BERRY), "◈ ", last.provider, " · ", last.model, ":",
              pcol(app, P_RESET));
        print(lcon);
    }
    return 0;
}

fn run_plain_repl(app: AppState&) -> i32 {
    print(pcol2(app, P_BOLD, P_HOT), "✿ (=^･ω･^=) nyaswarm (plain mode)",
          pcol(app, P_RESET), " · [", app.provider_id, "] ", app.model);
    print(pcol(app, P_MAUVE), "cfg:", pcol(app, P_RESET), " ", app.base_dir,
          "  |  ", pcol(app, P_MAUVE), "ctx:", pcol(app, P_RESET), " ", app.session.jsonl_path);

    var line: u8[>..] = [];
    loop {
        write_stdout(str("\n", pcol2(app, P_BOLD, P_BERRY), "nya [", app.provider_id,
                         ":", app.model, "] ❯", pcol(app, P_RESET), " "));
        flush_stdout();
        line.clear();
        if !read_line(line) { break; }
        let trimmed = trim_end(line);
        if trimmed.len == 0 { continue; }
        let cmd = str(trimmed);

        if cmd == "/quit" || cmd == "/exit" { break; }
        if cmd == "/help" {
            print("Commands: /model [id], /models [refresh], /add-model <prov> <id> [...], ",
                  "/add-provider <id> <url> [...], /set-key <prov> <key>, /config, /reload, ",
                  "/provider <id>, /context [raw], /sessions, /new, /export md, /attach <img>, ",
                  "/swarm <q>, /stream, /tools, /reasoning, /auto, /quit");
            continue;
        }
        if cmd == "/reload" {
            ecosystem_load(app.eco, app.base_dir);
            print("Reloaded ", app.eco.providers.len, " providers, ", app.eco.models.len, " models");
            continue;
        }
        if cmd == "/config" {
            ecosystem_reload_if_changed(app.eco);
            print_config_plain(app);
            continue;
        }
        if cmd == "/models" || cmd == "/model" {
            ecosystem_reload_if_changed(app.eco);
            print_models_plain(app);
            continue;
        }
        if cmd == "/models refresh" {
            var err: u8[>..] = [];
            if catalog_refresh_provider(app.eco, app.provider_id, err) {
                print_models_plain(app);
            } else {
                write_stderr(str("error: ", err, "\n"));
            }
            continue;
        }
        if starts_with(cmd, "/model ") {
            ecosystem_reload_if_changed(app.eco);
            let q = cmd[7..];
            let m = ecosystem_find_model(app.eco, q, app.provider_id);
            if m {
                set_cap_str(app.provider_id, m.provider_id);
                set_cap_str(app.model, m.id);
            } else {
                set_cap_str(app.model, q);
            }
            session_record_switch(app.session, app.provider_id, app.model);
            print("Switched to [", app.provider_id, "] ", app.model);
            continue;
        }
        if starts_with(cmd, "/provider ") {
            ecosystem_reload_if_changed(app.eco);
            let q = cmd[10..];
            let p = ecosystem_find_provider(app.eco, q);
            if p {
                set_cap_str(app.provider_id, p.id);
                let fm = first_model_for_prov(app.eco, p.id);
                if fm.len > 0 { set_cap_str(app.model, fm); }
                session_record_switch(app.session, app.provider_id, app.model);
                print("Switched to [", app.provider_id, "] ", app.model);
            } else {
                print("Unknown provider '", q, "'");
            }
            continue;
        }
        if starts_with(cmd, "/set-key ") {
            let rest = cmd[9..];
            let sp = find(rest, " ");
            if sp > 0 {
                let pid = rest[..sp];
                let val = trim_start(rest[sp + 1..]);
                if ecosystem_set_api_key(app.eco, pid, val) {
                    print("Updated ", app.base_dir, "/api.json for ", pid);
                }
            }
            continue;
        }
        if cmd == "/context" { print_context_plain(app, false); continue; }
        if cmd == "/context raw" { print_context_plain(app, true); continue; }
        if cmd == "/sessions" { print_sessions_plain(app); continue; }
        if cmd == "/export md" || cmd == "/export" {
            if session_export_md(app.session, "") {
                print("Exported: ", app.session.md_path);
            }
            continue;
        }
        if cmd == "/new" || cmd == "/clear" {
            let sys = str(app.session.system_prompt);
            session_new(app.session, app.base_dir, "", app.provider_id, app.model, sys);
            print("New session: ", app.session.jsonl_path);
            continue;
        }
        if starts_with(cmd, "/attach ") {
            set_cap_str(app.attached_image, cmd[8..]);
            print("Attached: ", app.attached_image);
            continue;
        }
        if cmd == "/stream" { app.stream = !app.stream; continue; }
        if cmd == "/tools" { app.tools_enabled = !app.tools_enabled; continue; }
        if cmd == "/reasoning" {
            app.reasoning_enabled = !app.reasoning_enabled;
            app.show_reasoning = app.reasoning_enabled;
            continue;
        }
        if cmd == "/auto" { app.auto_approve = !app.auto_approve; continue; }
        if starts_with(cmd, "/swarm ") {
            var saved_p: u8[..64] = [];
            var saved_m: u8[..128] = [];
            set_cap_str(saved_p, app.provider_id);
            set_cap_str(saved_m, app.model);
            var swarm_provs: u8[..64][>..] = [];
            var swarm_mods: u8[..128][>..] = [];
            var kbuf: u8[>..] = [];
            var hbuf: u8[>..] = [];
            var pfbuf: u8[>..] = [];
            for &pc in app.eco.providers {
                let fm = if strcasecmp_ascii(pc.id, saved_p) == 0 {
                    saved_m[..]
                } else {
                    first_model_for_prov(app.eco, pc.id)
                };
                if fm.len == 0 { continue; }
                if !ecosystem_resolve_api_key(app.eco, pc.id, kbuf, hbuf, pfbuf) && pc.env_key.len > 0 {
                    continue;
                }
                var sp: u8[..64] = [];
                var sm: u8[..128] = [];
                set_cap_str(sp, pc.id);
                set_cap_str(sm, fm);
                swarm_provs.push(sp);
                swarm_mods.push(sm);
            }
            for idx in swarm_provs.len {
                set_cap_str(app.provider_id, swarm_provs[idx]);
                set_cap_str(app.model, swarm_mods[idx]);
                run_single_prompt_plain(app, cmd[7..]);
            }
            set_cap_str(app.provider_id, saved_p);
            set_cap_str(app.model, saved_m);
            continue;
        }

        run_single_prompt_plain(app, cmd);
    }
    return 0;
}

fn print_usage() {
    print("""
        nyaswarm — Goose pink agentic CLI harness (JSON-driven ecosystem)
        Usage: nyaswarm [options]

        Options:
          --base-dir <dir>    Base config/session folder (default: ~/.nyaswarm)
          --provider <id>     Provider ID from ~/.nyaswarm/providers/*.json
          --model <id|alias>  Model ID, alias, or provider:model
          --session <id|path> Resume existing ~/.nyaswarm/sessions/<id>.jsonl
          --prompt <text>     Single-shot prompt mode (non-interactive)
          --image <path>      Attach image file for multimodal prompt
          --plain             Run plain line-mode REPL instead of full-screen pink TUI
          --no-stream         Disable SSE token streaming
          --no-tools          Disable agentic workspace tool calling
          --no-reasoning      Disable reasoning / reasoning_effort parameters
          --auto-approve      Auto-approve write_file and run_shell tools
          --no-color          Disable ANSI TrueColor styling
          --reset-defaults    Write default providers, models, and MANUAL.md into base dir
          --list-models       Print loaded models from ~/.nyaswarm/models/*.json
          --config            Print loaded providers, api.json status, and models
          --sessions          List saved transparent JSONL sessions and exit
          --help              Show this help
        """);
}

fn main() {
    var base_dir: u8[>..] = [];
    default_base_dir(base_dir);
    var req_provider: u8[>..] = [];
    var req_model: u8[>..] = [];
    var resume_sess: u8[>..] = [];
    var single_prompt: u8[>..] = [];
    var has_single_prompt = false;
    var attach_img: u8[>..] = [];
    var plain_mode = false;
    var list_models = false;
    var show_config = false;
    var list_sessions = false;
    var reset_defaults = false;
    var opt_stream = true;
    var opt_tools = true;
    var opt_reasoning = true;
    var opt_auto = false;
    var nocolor_env: u8[>..] = [];
    var opt_nocolor = env("NO_COLOR", nocolor_env);

    {
        let argc = arg_count();
        var a: u8[>..] = [];
        var i: i64 = 1;
        while i < argc {
            a.clear();
            arg(i, a);
            if a == "--help" || a == "-h" {
                print_usage();
                exit(0);
            } else if a == "--base-dir" && i + 1 < argc {
                i += 1;
                base_dir.clear();
                arg(i, base_dir);
            } else if a == "--provider" && i + 1 < argc {
                i += 1;
                req_provider.clear();
                arg(i, req_provider);
            } else if a == "--model" && i + 1 < argc {
                i += 1;
                req_model.clear();
                arg(i, req_model);
            } else if a == "--session" && i + 1 < argc {
                i += 1;
                resume_sess.clear();
                arg(i, resume_sess);
            } else if a == "--prompt" && i + 1 < argc {
                i += 1;
                single_prompt.clear();
                arg(i, single_prompt);
                has_single_prompt = true;
            } else if a == "--image" && i + 1 < argc {
                i += 1;
                attach_img.clear();
                arg(i, attach_img);
            } else if a == "--plain" {
                plain_mode = true;
            } else if a == "--no-stream" {
                opt_stream = false;
            } else if a == "--no-tools" {
                opt_tools = false;
            } else if a == "--no-reasoning" {
                opt_reasoning = false;
            } else if a == "--auto-approve" {
                opt_auto = true;
            } else if a == "--no-color" {
                opt_nocolor = true;
            } else if a == "--reset-defaults" {
                reset_defaults = true;
            } else if a == "--list-models" {
                list_models = true;
            } else if a == "--config" {
                show_config = true;
            } else if a == "--sessions" {
                list_sessions = true;
            } else {
                write_stderr(str("Unknown argument: ", a, " (try --help)\n"));
                exit(1);
            }
            i += 1;
        }
    }

    load_env_file(str(base_dir, "/.env"));
    load_env_file(".env");

    if reset_defaults {
        ecosystem_write_defaults(base_dir, true);
    }

    var eco_inst: u8[>..] = [];
    var eco_arena: u8[>..] = [];
    var eco_provs: ProviderCfg[>..] = [];
    var eco_mods: ModelCfg[>..] = [];
    var eco_keys: ApiEntry[>..] = [];
    var eco = Ecosystem {
        default_instructions: eco_inst,
        arena: eco_arena,
        providers: eco_provs,
        models: eco_mods,
        api_keys: eco_keys,
        ..
    };
    ecosystem_load(eco, base_dir);

    var s_sys: u8[>..] = [];
    var s_arena: u8[>..] = [];
    var s_msgs: Msg[>..] = [];
    var session = Session {
        system_prompt: s_sys,
        arena: s_arena,
        msgs: s_msgs,
        ..
    };
    session_init(session, base_dir);

    var app = AppState {
        session: session,
        eco: eco,
        stream: opt_stream,
        tools_enabled: opt_tools,
        reasoning_enabled: opt_reasoning,
        show_reasoning: opt_reasoning,
        auto_approve: opt_auto,
        no_color: opt_nocolor,
        ..
    };
    set_cap_str(app.base_dir, base_dir);
    if attach_img.len > 0 { set_cap_str(app.attached_image, attach_img); }

    if eco.models.len > 0 {
        var pick: i64 = 0;
        for m, idx in eco.models {
            if ecosystem_provider_has_auth(eco, m.provider_id) {
                pick = idx;
                break;
            }
        }
        set_cap_str(app.provider_id, eco.models[pick].provider_id);
        set_cap_str(app.model, eco.models[pick].id);
    } else if eco.providers.len > 0 {
        set_cap_str(app.provider_id, eco.providers[0].id);
        set_cap_str(app.model, "default");
    } else {
        set_cap_str(app.provider_id, "openrouter");
        set_cap_str(app.model, "deepseek/deepseek-v4.1-flash-1017");
    }

    if req_provider.len > 0 {
        let p = ecosystem_find_provider(eco, req_provider);
        if !p {
            write_stderr(str("Unknown provider '", req_provider, "' in ", base_dir, "/providers/\n"));
            exit(1);
        }
        set_cap_str(app.provider_id, p.id);
        let fm = first_model_for_prov(eco, p.id);
        if fm.len > 0 { set_cap_str(app.model, fm); }
    }

    if req_model.len > 0 {
        let m = ecosystem_find_model(eco, req_model, app.provider_id);
        if m {
            set_cap_str(app.provider_id, m.provider_id);
            set_cap_str(app.model, m.id);
        } else {
            set_cap_str(app.model, req_model);
        }
    }

    if show_config {
        print_config_plain(app);
        exit(0);
    }
    if list_models {
        print_models_plain(app);
        exit(0);
    }
    if list_sessions {
        print_sessions_plain(app);
        exit(0);
    }

    if resume_sess.len > 0 {
        if !session_load(session, base_dir, resume_sess) {
            write_stderr(str("Failed to load session: ", resume_sess, "\n"));
            exit(1);
        }
        if req_provider.len == 0 && session.active_provider.len > 0 {
            set_cap_str(app.provider_id, session.active_provider);
        }
        if req_model.len == 0 && session.active_model.len > 0 {
            set_cap_str(app.model, session.active_model);
        }
    } else {
        if !session_new(session, base_dir, "", app.provider_id, app.model, eco.default_instructions) {
            write_stderr(str("Failed to initialize session storage in ", base_dir, "\n"));
            exit(1);
        }
    }

    var rc: i32 = 0;
    if has_single_prompt {
        rc = run_single_prompt_plain(app, single_prompt);
    } else if plain_mode || posix_isatty(0) == 0 || posix_isatty(1) == 0 {
        rc = run_plain_repl(app);
    } else {
        rc = tui_run(app);
    }

    if !has_single_prompt {
        print("\n", pcol(app, P_HOT), "✿ nyaswarm context saved transparently at:",
              pcol(app, P_RESET), " ", session.jsonl_path,
              " (", session.msgs.len, " msgs, ", session.file_bytes, " bytes)");
    }
    if rc != 0 { exit(rc); }
}
