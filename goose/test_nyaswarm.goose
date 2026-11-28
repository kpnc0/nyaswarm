import std;
import os;
import json;
import base64;
import nya_buf;
import nya_json;
import nya_store;
import nya_config;
import nya_provider;
import nya_tools;

var g_pass: i64 = 0;
var g_fail: i64 = 0;

fn check(cond: bool, msg: const u8[:]) {
    if cond {
        g_pass += 1;
    } else {
        g_fail += 1;
        print("FAIL: ", msg);
    }
}

fn check_eq_str(actual: const u8[:], expected: const u8[:], msg: const u8[:]) {
    if actual == expected {
        g_pass += 1;
    } else {
        g_fail += 1;
        print("FAIL: ", msg, " (got '", actual, "', expected '", expected, "')");
    }
}

fn check_eq_i64(actual: i64, expected: i64, msg: const u8[:]) {
    if actual == expected {
        g_pass += 1;
    } else {
        g_fail += 1;
        print("FAIL: ", msg, " (got ", actual, ", expected ", expected, ")");
    }
}

fn make_temp_dir(prefix: const u8[:]) -> u8[>..] {
    var tmp: u8[>..] = [];
    if posix_mkdtemp(prefix, tmp) != 0 {
        check(false, "posix_mkdtemp failed");
    }
    return tmp;
}

// ---- Suite 1: Buffers, string helpers, MIME detection, Base64 ----
fn test_buf_and_base64() {
    print("[Suite 1] buf, arena, mime, base64...");
    var arena: u8[>..] = [];
    let s1 = arena_put(arena, "hello");
    let s2 = arena_put(arena, " nyaswarm!");
    check_eq_str(arena_get(arena, s1), "hello", "arena_get s1");
    check_eq_str(arena_get(arena, s2), " nyaswarm!", "arena_get s2");

    var cap_s: u8[..8] = [];
    set_cap_str(cap_s, "0123456789abcdef");
    check_eq_i64(cap_s.len, 8, "set_cap_str truncates to cap");
    check_eq_str(cap_s, "01234567", "set_cap_str content");

    check(strcasecmp_ascii("OpenRouter", "openrouter") == 0, "strcasecmp_ascii eq");
    check(strcasecmp_ascii("alpha", "beta") < 0, "strcasecmp_ascii lt");
    check(strcasestr_ascii("Hello DeepSeek World", "deepseek") == 6, "strcasestr_ascii hit");
    check(strcasestr_ascii("Hello World", "missing") == -1, "strcasestr_ascii miss");

    check_eq_str(guess_image_mime("photo.jpg"), "image/jpeg", "mime jpg");
    check_eq_str(guess_image_mime("anim.WEBP"), "image/webp", "mime webp");
    check_eq_str(guess_image_mime("pic.png"), "image/png", "mime png");

    var b64: u8[>..] = [];
    base64::encode(b64, "nyaswarm!");
    check_eq_str(b64, "bnlhc3dhcm0h", "base64 encode");
}

// ---- Suite 2: JSON parse, accessors, and stringify round-trip ----
fn test_json_parse_and_stringify() {
    print("[Suite 2] JSON parse & stringify...");
    let sample = """{"id":"m1","nested":{"ok":true,"n":42,"pi":3.14,"esc":"a\"b\nc"},"arr":[10,20,30]}""";
    var doc: json::Node[>..] = [];
    var dec: u8[>..] = [];
    let root, err = json::parse(sample, doc, dec);
    check(err == "", "json parse sample ok");
    guard root else { return; }

    let idv, has_id = j_get_str(root, "id");
    check(has_id, "has id");
    check_eq_str(idv, "m1", "id value");

    let nest = json::member(root, "nested");
    check(j_is_obj(nest), "nested is obj");
    check(j_get_bool(nest, "ok", false), "nested.ok == true");
    check_eq_i64(j_get_i64(nest, "n", -1), 42, "nested.n == 42");
    let pi = j_get_f64(nest, "pi", 0.0);
    check(pi > 3.13 && pi < 3.15, "nested.pi ~ 3.14");
    let esc, has_esc = j_get_str(nest, "esc");
    check(has_esc && esc == "a\"b\nc", "escaped string decoded");

    let arr = json::member(root, "arr");
    check(j_is_array(arr), "arr is array");
    check_eq_i64(j_arr_len(arr), 3, "arr len == 3");
    let a1 = j_arr_get(arr, 1);
    let a1v, a1ok = json::as_i64(a1);
    check(a1ok && a1v == 20, "arr[1] == 20");

    var out: u8[>..] = [];
    assert(root);
    j_stringify(root, out, false, 0);
    var doc2: json::Node[>..] = [];
    var dec2: u8[>..] = [];
    let root2, err2 = json::parse(out, doc2, dec2);
    check(err2 == "" && j_get_i64(json::member(root2, "nested"), "n", 0) == 42, "stringify roundtrip");
}

// ---- Suite 3: Session JSONL store, switch, fork, rewind, export, list ----
fn test_store_roundtrip() {
    print("[Suite 3] session store...");
    let dir = make_temp_dir("/tmp/nyaswarm_goose_store_");

    var s_sys: u8[>..] = [];
    var s_ar: u8[>..] = [];
    var s_ms: Msg[>..] = [];
    var s = Session { system_prompt: s_sys, arena: s_ar, msgs: s_ms, .. };
    session_init(s, dir);
    check(session_new(s, dir, "sess_alpha", "openrouter", "deepseek/deepseek-v4.1-flash-1017", "You are pink."), "session_new");
    check(session_add_msg(s, Role.User, "user", "local", "Hello Goose"), "add user msg");
    check(session_add_msg(s, Role.Assistant, "openrouter", "deepseek/deepseek-v4.1-flash-1017",
                          "Hi there!", "thinking step", "[{\"type\":\"reasoning.text\"}]",
                          "", "", "[{\"id\":\"call_1\",\"type\":\"function\",\"function\":{\"name\":\"list_dir\",\"arguments\":\"{}\"}}]",
                          "", "", 12, 34, 56), "add assistant msg");
    check(session_add_msg(s, Role.Tool, "local", "nyaswarm-tool",
                          "a.txt\nb.txt", "", "", "", "", "", "call_1", "list_dir", 0, 0, 0), "add tool msg");
    check(session_record_switch(s, "groq", "qwen/qwen3.8-27b"), "session_record_switch");

    var l_sys: u8[>..] = [];
    var l_ar: u8[>..] = [];
    var l_ms: Msg[>..] = [];
    var loaded = Session { system_prompt: l_sys, arena: l_ar, msgs: l_ms, .. };
    session_init(loaded, dir);
    check(session_load(loaded, dir, "sess_alpha"), "session_load by id");
    check_eq_str(loaded.system_prompt, "You are pink.", "loaded system prompt");
    check_eq_str(loaded.active_provider, "groq", "loaded active_provider after switch");
    check_eq_str(loaded.active_model, "qwen/qwen3.8-27b", "loaded active_model after switch");
    check_eq_i64(loaded.msgs.len, 3, "loaded 3 messages");
    check_eq_str(arena_get(loaded.arena, loaded.msgs[1].reasoning), "thinking step", "loaded reasoning");
    check_eq_str(loaded.msgs[2].tool_call_id, "call_1", "loaded tool_call_id");

    // Fork & rewind
    var f_sys: u8[>..] = [];
    var f_ar: u8[>..] = [];
    var f_ms: Msg[>..] = [];
    var forked = Session { system_prompt: f_sys, arena: f_ar, msgs: f_ms, .. };
    session_init(forked, dir);
    check(session_fork(loaded, forked, "sess_beta"), "session_fork");
    check_eq_i64(forked.msgs.len, 3, "forked has 3 msgs");
    check(session_rewind(forked, 1), "session_rewind to 1");
    check_eq_i64(forked.msgs.len, 1, "forked len after rewind == 1");

    // Export markdown & check file contents
    check(session_export_md(loaded, ""), "session_export_md");
    var md_buf: u8[>..] = [];
    check(read_file(loaded.md_path, md_buf) && find(md_buf, "Hello Goose") >= 0 && find(md_buf, "thinking step") >= 0,
          "exported markdown contains prompt & reasoning");

    let list = session_list(dir);
    check_eq_i64(list.len, 2, "session_list sees 2 sessions");

    remove_tree_best_effort(dir);
}

// ---- Suite 4: Dynamic config ecosystem, defaults, auth-lock, hot-reload ----
fn test_ecosystem_defaults_and_reload() {
    print("[Suite 4] config ecosystem, auth-lock & hot-reload...");
    var dir_raw = make_temp_dir("/tmp/nyaswarm_goose_eco_");
    var dir: u8[..512] = [];
    set_cap_str(dir, dir_raw);

    // Isolate environment keys so auth lock behavior is deterministic
    var saved_or: u8[>..] = [];
    let had_or = env("OPENROUTER_API_KEY", saved_or);
    var saved_gq: u8[>..] = [];
    let had_gq = env("GROQ_API_KEY", saved_gq);
    var saved_nv: u8[>..] = [];
    let had_nv = env("NVIDIA_API_KEY", saved_nv);
    posix_unsetenv("OPENROUTER_API_KEY");
    posix_unsetenv("GROQ_API_KEY");
    posix_unsetenv("NVIDIA_API_KEY");

    var e_inst: u8[>..] = [];
    var e_ar: u8[>..] = [];
    var e_provs: ProviderCfg[>..] = [];
    var e_mods: ModelCfg[>..] = [];
    var e_keys: ApiEntry[>..] = [];
    var eco = Ecosystem {
        default_instructions: e_inst,
        arena: e_ar,
        providers: e_provs,
        models: e_mods,
        api_keys: e_keys,
        ..
    };
    ecosystem_init(eco, dir[..]);
    check(ecosystem_load(eco, dir[..]), "ecosystem_load writes defaults");
    check_eq_i64(eco.providers.len, 3, "3 default providers");
    check_eq_i64(eco.models.len, 16, "16 default models");
    check(find(eco.default_instructions, "nyaswarm") >= 0, "default instructions loaded");

    var man_buf: u8[>..] = [];
    check(read_file(str(dir, "/MANUAL.md"), man_buf) && find(man_buf, "ASD-STE100") >= 0, "MANUAL.md ASD-STE100 written");

    let qwen = ecosystem_find_model(eco, "qwen", "");
    check(qwen && qwen.id == "qwen/qwen3.8-27b", "find model by alias qwen");

    check(!ecosystem_provider_has_auth(eco, "openrouter"), "openrouter locked without env/api.json key");
    check(ecosystem_set_api_key(eco, "openrouter", "sk-goose-test-123"), "ecosystem_set_api_key");
    check(ecosystem_provider_has_auth(eco, "openrouter"), "openrouter unlocked after set-key");

    // Save custom provider + model with nostream-notools override
    var p = ProviderCfg { .. };
    set_cap_str(p.id, "custom");
    set_cap_str(p.chat_url, "http://127.0.0.1:9999/v1/chat");
    set_cap_str(p.auth_header, "Authorization");
    set_cap_str(p.auth_prefix, "Bearer");
    check(ecosystem_save_provider(eco, p), "ecosystem_save_provider");

    var m = ModelCfg { .. };
    set_cap_str(m.provider_id, "custom");
    set_cap_str(m.id, "tiny-local");
    set_cap_str(m.alias, "tiny");
    m.stream = false;
    m.tools = false;
    m.reasoning = false;
    check(ecosystem_save_model(eco, m, ""), "ecosystem_save_model");

    // Touch instructions.md externally and force signature drift to test hot-reload
    let inst_path = str(dir, "/instructions/instructions.md");
    check(write_file_atomic(inst_path, "Custom STE hot-reloaded prompt."), "overwrite instructions.md");
    eco.config_sig ^= 1;
    check(ecosystem_reload_if_changed(eco), "ecosystem_reload_if_changed triggers");
    check_eq_str(eco.default_instructions, "Custom STE hot-reloaded prompt.", "instructions hot-reloaded");
    check(ecosystem_find_provider(eco, "custom") != null, "custom provider loaded");
    let tiny = ecosystem_find_model(eco, "tiny", "");
    check(tiny && !tiny.stream && !tiny.tools, "custom nostream-notools model loaded");

    // Restore env vars
    if had_or { posix_setenv("OPENROUTER_API_KEY", saved_or, 1); }
    if had_gq { posix_setenv("GROQ_API_KEY", saved_gq, 1); }
    if had_nv { posix_setenv("NVIDIA_API_KEY", saved_nv, 1); }
    remove_tree_best_effort(dir);
}

// ---- Suite 5: Workspace tools safety guards & execution ----
fn test_tools_safety_and_exec() {
    print("[Suite 5] tools schema, safety & execution...");
    let schema = tools_schema_json();
    check(find(schema, "list_dir") >= 0 && find(schema, "read_file") >= 0 &&
          find(schema, "search_text") >= 0 && find(schema, "write_file") >= 0 &&
          find(schema, "run_shell") >= 0, "tools schema has all 5 tools");
    check(tool_is_mutative("write_file") && tool_is_mutative("run_shell"), "mutative tools identified");
    check(!tool_is_mutative("read_file") && !tool_is_mutative("list_dir"), "readonly tools identified");

    let tc_json = """[{"id":"c1","type":"function","function":{"name":"write_file","arguments":"{\"path\":\".tmp_goose_ws/hello.txt\",\"content\":\"alpha\\nbeta\\ngamma\"}"}}]""";
    var calls: ToolCall[>..] = [];
    var args_arena: u8[>..] = [];
    check(tools_parse_calls(tc_json, calls, args_arena) && calls.len == 1, "tools_parse_calls");

    fn deny_cb(name: const u8[:], sum: const u8[:]) -> bool { return false; }
    fn allow_cb(name: const u8[:], sum: const u8[:]) -> bool { return true; }

    var out: u8[>..] = [];
    // Denied write_file
    check(tools_execute(calls[0], args_arena, false, out, deny_cb), "write_file denied when callback returns false");
    check_eq_str(out, "denied by user", "denied output text");

    // Approved write_file
    ensure_dir_recursive(".tmp_goose_ws");
    check(!tools_execute(calls[0], args_arena, false, out, allow_cb), "write_file allowed when confirmed");
    check(find(out, "wrote ") >= 0, "write_file confirmation msg");

    // read_file
    var rf_arena: u8[>..] = [];
    var rf = ToolCall { .. };
    set_cap_str(rf.name, "read_file");
    rf.args = arena_put(rf_arena, """{"path":".tmp_goose_ws/hello.txt","start_line":2,"end_line":3}""");
    check(!tools_execute(rf, rf_arena, true, out, allow_cb), "read_file executed");
    check(find(out, "2: beta") >= 0 && find(out, "3: gamma") >= 0, "read_file line slice");

    // search_text
    var st = ToolCall { .. };
    set_cap_str(st.name, "search_text");
    st.args = arena_put(rf_arena, """{"pattern":"beta","path":".tmp_goose_ws"}""");
    check(!tools_execute(st, rf_arena, true, out, allow_cb), "search_text executed");
    check(find(out, "beta") >= 0, "search_text finds match");

    // Path traversal blocked
    var bad_p = ToolCall { .. };
    set_cap_str(bad_p.name, "read_file");
    bad_p.args = arena_put(rf_arena, """{"path":"../etc/passwd"}""");
    check(!tools_execute(bad_p, rf_arena, true, out, allow_cb), "path traversal non-denied");
    check(find(out, "error:") >= 0, "path traversal blocked with error");

    // Destructive shell blocked even with auto_approve
    var bad_sh = ToolCall { .. };
    set_cap_str(bad_sh.name, "run_shell");
    bad_sh.args = arena_put(rf_arena, """{"command":"rm -rf /"}""");
    check(!tools_execute(bad_sh, rf_arena, true, out, allow_cb), "destructive shell non-denied");
    check(find(out, "blocked destructive") >= 0, "destructive shell blocked");

    // Benign shell
    var ok_sh = ToolCall { .. };
    set_cap_str(ok_sh.name, "run_shell");
    ok_sh.args = arena_put(rf_arena, """{"command":"echo goose_shell_ok"}""");
    check(!tools_execute(ok_sh, rf_arena, true, out, allow_cb), "benign shell allowed");
    check(find(out, "goose_shell_ok") >= 0, "benign shell stdout captured");

    remove_tree_best_effort(".tmp_goose_ws");
}

// ---- Suite 6: HTTP SSE streaming, embeddings, nostream-notools & cancel ----
fn test_provider_sse_and_embeddings() {
    print("[Suite 6] provider SSE streaming, nostream-notools & embeddings...");
    var mock_port_buf: u8[>..] = [];
    if !env("NYASWARM_TEST_MOCK_PORT", mock_port_buf) || mock_port_buf.len == 0 {
        print("  (skipped Suite 6: NYASWARM_TEST_MOCK_PORT not set)");
        return;
    }

    let base_url = str("http://127.0.0.1:", mock_port_buf);
    var dir_raw = make_temp_dir("/tmp/nyaswarm_goose_http_");
    var dir: u8[..512] = [];
    set_cap_str(dir, dir_raw);

    var e_inst: u8[>..] = [];
    var e_ar: u8[>..] = [];
    var e_provs: ProviderCfg[>..] = [];
    var e_mods: ModelCfg[>..] = [];
    var e_keys: ApiEntry[>..] = [];
    var eco = Ecosystem {
        default_instructions: e_inst,
        arena: e_ar,
        providers: e_provs,
        models: e_mods,
        api_keys: e_keys,
        ..
    };
    ecosystem_init(eco, dir);
    ecosystem_load(eco, dir);

    var p = ProviderCfg { .. };
    set_cap_str(p.id, "mock");
    set_cap_str(p.chat_url, str(base_url, "/chat"));
    set_cap_str(p.auth_header, "Authorization");
    set_cap_str(p.auth_prefix, "Bearer");
    set_cap_str(p.reasoning_mode, "openrouter_object");
    ecosystem_save_provider(eco, p);
    ecosystem_set_api_key(eco, "mock", "sk-mock");

    var m_stream = ModelCfg { .. };
    set_cap_str(m_stream.provider_id, "mock");
    set_cap_str(m_stream.id, "mock-stream");
    m_stream.stream = true;
    m_stream.tools = true;
    m_stream.reasoning = true;
    ecosystem_save_model(eco, m_stream, "");

    var m_ns = ModelCfg { .. };
    set_cap_str(m_ns.provider_id, "mock");
    set_cap_str(m_ns.id, "mock-nostream");
    m_ns.stream = false;
    m_ns.tools = false;
    m_ns.reasoning = false;
    ecosystem_save_model(eco, m_ns, "");

    var m_emb = ModelCfg { .. };
    set_cap_str(m_emb.provider_id, "mock");
    set_cap_str(m_emb.id, "mock-embed");
    set_cap_str(m_emb.api_type, "embeddings");
    set_cap_str(m_emb.chat_url, str(base_url, "/embeddings"));
    ecosystem_save_model(eco, m_emb, "");

    var s_sys: u8[>..] = [];
    var s_ar: u8[>..] = [];
    var s_ms: Msg[>..] = [];
    var sess = Session { system_prompt: s_sys, arena: s_ar, msgs: s_ms, .. };
    session_init(sess, dir);
    session_new(sess, dir, "http_sess", "mock", "mock-stream", "Test sys");
    session_add_msg(sess, Role.User, "user", "local", "Say hi");

    // 6a. SSE stream + reasoning_details + tool_calls delta
    var delta_seen: i64 = 0;
    fn on_delta(k: DeltaKind, txt: const u8[:]) {
        delta_seen += 1;
    }
    fn no_cancel() -> bool { return false; }

    var r_c: u8[>..] = [];
    var r_r: u8[>..] = [];
    var r_rr: u8[>..] = [];
    var r_tc: u8[>..] = [];
    var resp = ChatResponse {
        content: r_c,
        reasoning: r_r,
        reasoning_raw_json: r_rr,
        tool_calls_json: r_tc,
        ..
    };
    var opts = ChatOpts { stream: true, reasoning: true, tools_enabled: true, tools_schema_json: tools_schema_json(), .. };
    let ok1 = provider_chat(eco, "mock", "mock-stream", sess, opts, resp, on_delta, no_cancel);
    check(ok1, "SSE provider_chat ok");
    check_eq_str(resp.content, "Hello from SSE!", "SSE assembled content");
    check_eq_str(resp.reasoning, "think!", "SSE assembled reasoning");
    check(find(resp.tool_calls_json, "list_dir") >= 0, "SSE assembled tool call");
    check_eq_i64(resp.prompt_tokens, 11, "SSE prompt_tokens");
    check_eq_i64(resp.completion_tokens, 22, "SSE completion_tokens");
    check(delta_seen >= 2, "SSE deltas fired");

    // 6b. Per-model nostream-notools override
    chat_response_reset(resp);
    let ok2 = provider_chat(eco, "mock", "mock-nostream", sess, opts, resp, on_delta, no_cancel);
    check(ok2, "nostream-notools provider_chat ok");
    check(find(resp.content, "NOSTREAM_OK") >= 0, "nostream response received without stream/tools");

    // 6c. Embeddings endpoint
    chat_response_reset(resp);
    let ok3 = provider_chat(eco, "mock", "mock-embed", sess, opts, resp, on_delta, no_cancel);
    check(ok3 && find(resp.content, "Embedding vector (dim=4)") >= 0, "embeddings formatted");

    // 6d. Cancel callback aborts mid-stream
    chat_response_reset(resp);
    var polls: i64 = 0;
    fn cancel_soon() -> bool {
        polls += 1;
        return polls >= 2;
    }
    let ok4 = provider_chat(eco, "mock", "mock-stream", sess, opts, resp, on_delta, cancel_soon);
    check(!ok4 && resp.cancelled, "cancel callback stops SSE stream cleanly");

    remove_tree_best_effort(dir);
}

fn main() {
    print("=== nyaswarm Goose Unit Test Suite ===");
    test_buf_and_base64();
    test_json_parse_and_stringify();
    test_store_roundtrip();
    test_ecosystem_defaults_and_reload();
    test_tools_safety_and_exec();
    test_provider_sse_and_embeddings();
    print("Summary: ", g_pass, " passed, ", g_fail, " failed");
    if g_fail > 0 { exit(1); }
}
