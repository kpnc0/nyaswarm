import std;
import os;
import json;
import nya_buf;
import nya_json;
import nya_store;
import nya_config;
import nya_provider;

let TOOLS_SCHEMA = """
[{"type":"function","function":{"name":"list_dir","description":"List files and subdirectories in a workspace directory.","parameters":{"type":"object","properties":{"path":{"type":"string","description":"Relative directory path (default '.')"}},"required":[]}}},{"type":"function","function":{"name":"read_file","description":"Read lines from a text file in the workspace.","parameters":{"type":"object","properties":{"path":{"type":"string","description":"File path to read"},"start_line":{"type":"integer","description":"1-based start line (default 1)"},"end_line":{"type":"integer","description":"1-based end line inclusive (default 160)"}},"required":["path"]}}},{"type":"function","function":{"name":"search_text","description":"Search for a substring across workspace files.","parameters":{"type":"object","properties":{"pattern":{"type":"string","description":"Substring to search for"},"path":{"type":"string","description":"Subdirectory to search (default '.')"}},"required":["pattern"]}}},{"type":"function","function":{"name":"write_file","description":"Create or overwrite a file in the workspace.","parameters":{"type":"object","properties":{"path":{"type":"string","description":"Target file path"},"content":{"type":"string","description":"Full file contents"}},"required":["path","content"]}}},{"type":"function","function":{"name":"run_shell","description":"Run a shell command in the workspace directory.","parameters":{"type":"object","properties":{"command":{"type":"string","description":"Shell command to execute"}},"required":["command"]}}}]
""";

struct ToolCall {
    id: u8[..128],
    name: u8[..64],
    args: Span
}

fn tools_schema_json() -> const u8[:] {
    return trim(TOOLS_SCHEMA);
}

fn tool_is_mutative(tool_name: const u8[:]) -> bool {
    return tool_name == "write_file" || tool_name == "run_shell";
}

fn path_is_safe_rel(path: const u8[:]) -> bool {
    if path.len == 0 { return false; }
    if path[0] == '/' { return false; }
    if path == ".." { return false; }
    if starts_with(path, "../") { return false; }
    if find(path, "/../") >= 0 { return false; }
    if ends_with(path, "/..") { return false; }
    return true;
}

fn is_destructive_cmd(cmd: const u8[:]) -> bool {
    if cmd.len == 0 { return true; }
    if find(cmd, "rm -rf /") >= 0 || find(cmd, "rm -fr /") >= 0 ||
       find(cmd, "mkfs") >= 0 || find(cmd, "dd if=") >= 0 ||
       find(cmd, ":(){ :|:& };:") >= 0 {
        return true;
    }
    return false;
}

fn tools_parse_calls(tool_calls_json: const u8[:], calls: ToolCall[>..]&, arena: u8[>..]&) -> bool {
    calls.clear();
    arena.clear();
    if tool_calls_json.len == 0 { return true; }
    var doc: json::Node[>..] = [];
    var dec: u8[>..] = [];
    let arr, _ = json::parse(tool_calls_json, doc, dec);
    if !arr || !j_is_array(arr) { return false; }

    var item = arr.first;
    while item {
        let id, has_id = j_get_str(item, "id");
        let fn_obj = json::member(item, "function");
        if fn_obj {
            let name, has_n = j_get_str(fn_obj, "name");
            let args, has_a = j_get_str(fn_obj, "arguments");
            if has_n && name.len > 0 {
                var tc = ToolCall { .. };
                set_cap_str(tc.id, if has_id { id } else { "call_0" });
                set_cap_str(tc.name, name);
                tc.args = arena_put(arena, if has_a { args } else { "{}" });
                calls.push(tc);
            }
        }
        item .= item.next;
    }
    return true;
}

fn exec_list_dir(path_in: const u8[:], out: u8[>..]&) {
    var path: u8[..1024] = [];
    set_cap_str(path, path_in);
    out.clear();
    let target = if path.len > 0 { path[..] } else { "." };
    if !path_is_safe_rel(target) {
        out.append("error: path must be relative inside workspace");
        return;
    }
    var names: u8[>..] = [];
    if !list_dir(target, names) {
        format(out, "error: cannot open '", target, "'");
        return;
    }
    var count: i64 = 0;
    each_split(names, '\n') { name =>
        if name.len > 0 && count < 200 {
            let full = str(target, "/", name);
            var mt: i64 = 0;
            var sz: i64 = 0;
            var isd: i32 = 0;
            var isr: i32 = 0;
            var isl: i32 = 0;
            if posix_file_stat(full, mt, sz, isd, isr, isl) == 0 {
                if isd != 0 { format(out, name, "/\n"); }
                else { format(out, name, " (", sz, " bytes)\n"); }
            } else {
                format(out, name, "\n");
            }
            count += 1;
            if count == 200 {
                out.append("... (truncated at 200 entries)\n");
            }
        }
    };
    if out.len == 0 { out.append("(empty directory)"); }
}

fn exec_read_file(path_in: const u8[:], var start_line: i64, var end_line: i64, out: u8[>..]&) {
    var path: u8[..1024] = [];
    set_cap_str(path, path_in);
    out.clear();
    if !path_is_safe_rel(path) {
        out.append("error: path must be relative inside workspace");
        return;
    }
    var raw: u8[>..] = [];
    if !read_file(path, raw) {
        format(out, "error: cannot read '", path, "'");
        return;
    }
    if start_line < 1 { start_line = 1; }
    if end_line < start_line { end_line = start_line + 159; }
    if end_line - start_line > 300 { end_line = start_line + 300; }

    var lineno: i64 = 0;
    var pos: i64 = 0;
    while pos < raw.len {
        let rel = find(raw[pos..], "\n");
        let line_end = if rel >= 0 { pos + rel + 1 } else { raw.len };
        lineno += 1;
        if lineno >= start_line {
            if lineno > end_line { break; }
            format(out, lineno, ": ", raw[pos .. line_end]);
            if out.len > 16384 {
                out.append("\n... (output truncated at 16 KB)\n");
                break;
            }
        }
        pos = line_end;
    }
    if out.len == 0 { out.append("(no lines in requested range)"); }
}

fn exec_search_text(pattern_in: const u8[:], path_in: const u8[:], out: u8[>..]&) {
    var pattern: u8[..512] = [];
    set_cap_str(pattern, pattern_in);
    var path: u8[..1024] = [];
    set_cap_str(path, path_in);
    out.clear();
    if pattern.len == 0 {
        out.append("error: pattern required");
        return;
    }
    let target = if path.len > 0 { path[..] } else { "." };
    if !path_is_safe_rel(target) {
        out.append("error: path must be relative inside workspace");
        return;
    }

    var dirs: u8[..512][>..<] = [];
    var d0: u8[..512] = [];
    set_cap_str(d0, target);
    dirs.push(d0);

    var matches: i64 = 0;
    while dirs.len > 0 && matches < 60 && out.len <= 16384 {
        let dir = dirs.pop();
        var names: u8[>..] = [];
        if !list_dir(dir, names) { continue; }
        each_split(names, '\n') { name =>
            if name.len > 0 && matches < 60 && out.len <= 16384 {
                if name == "." || name == ".." || name == ".git" || name == ".venv" ||
                   name == ".nyaswarm" || name == "build" {
                    // skip
                } else {
                    let full = if dir == "." { str(name) } else { str(dir, "/", name) };
                    var mt: i64 = 0;
                    var sz: i64 = 0;
                    var isd: i32 = 0;
                    var isr: i32 = 0;
                    var isl: i32 = 0;
                    if posix_file_stat(full, mt, sz, isd, isr, isl) == 0 && isl == 0 {
                        if isd != 0 {
                            var sub: u8[..512] = [];
                            set_cap_str(sub, full);
                            dirs.push(sub);
                        } else if isr != 0 && sz < 1048576 {
                            var fraw: u8[>..] = [];
                            if read_file(full, fraw) {
                                var lineno: i64 = 0;
                                each_split(fraw, '\n') { fline =>
                                    lineno += 1;
                                    if matches < 60 && find(fline, pattern) >= 0 {
                                        var clean = fline;
                                        if clean.len > 0 && clean[clean.len - 1] == '\r' {
                                            clean = clean[..clean.len - 1];
                                        }
                                        let clip = clean[..min(clean.len, 180)];
                                        format(out, full, ":", lineno, ": ", clip, "\n");
                                        matches += 1;
                                    }
                                };
                            }
                        }
                    }
                }
            }
        };
    }
    if matches == 0 { out.append("(no matches)"); }
}

fn exec_run_shell(cmd_in: const u8[:], out: u8[>..]&) {
    var cmd: u8[>..] = [];
    cmd.append(cmd_in);
    out.clear();
    if is_destructive_cmd(cmd) {
        out.append("error: blocked destructive shell command");
        return;
    }
    let code = posix_run_shell(cmd, out);
    format(out, "\n[exit code: ", code, "]");
}

fn tools_execute<OnConfirm>(call: ToolCall&, args_arena: const u8[:], auto_approve: bool,
                            out_text: u8[>..]&) -> bool {
    out_text.clear();
    var denied = false;
    let raw_args = arena_get(args_arena, call.args);
    var doc: json::Node[>..] = [];
    var dec: u8[>..] = [];
    let args, _ = json::parse(if raw_args.len > 0 { raw_args } else { "{}" }, doc, dec);
    guard args else {
        out_text.append("error: invalid JSON tool arguments");
        return false;
    }

    if call.name == "list_dir" {
        let p, _ = j_get_str(args, "path");
        exec_list_dir(p, out_text);
    } else if call.name == "read_file" {
        let p, _ = j_get_str(args, "path");
        let s = j_get_i64(args, "start_line", 1);
        let e = j_get_i64(args, "end_line", s + 159);
        exec_read_file(p, s, e, out_text);
    } else if call.name == "search_text" {
        let pat, _ = j_get_str(args, "pattern");
        let p, _ = j_get_str(args, "path");
        exec_search_text(pat, p, out_text);
    } else if call.name == "write_file" {
        let p, _ = j_get_str(args, "path");
        let c, _ = j_get_str(args, "content");
        if !path_is_safe_rel(p) {
            out_text.append("error: path must be relative inside workspace");
        } else {
            var ok = auto_approve;
            if !ok {
                let sum = str("write_file -> ", p, " (", c.len, " bytes)");
                ok = OnConfirm("write_file", sum);
            }
            if !ok {
                denied = true;
                out_text.append("denied by user");
            } else if write_file_atomic(p, c) {
                format(out_text, "wrote ", c.len, " bytes to ", p);
            } else {
                out_text.append("error: failed to write file");
            }
        }
    } else if call.name == "run_shell" {
        let cmd, _ = j_get_str(args, "command");
        if cmd.len == 0 {
            out_text.append("error: command required");
        } else if is_destructive_cmd(cmd) {
            out_text.append("error: blocked destructive shell command");
        } else {
            var ok = auto_approve;
            if !ok {
                let sum = str("run_shell: ", cmd[..min(cmd.len, 280)]);
                ok = OnConfirm("run_shell", sum);
            }
            if !ok {
                denied = true;
                out_text.append("denied by user");
            } else {
                exec_run_shell(cmd, out_text);
            }
        }
    } else {
        format(out_text, "error: unknown tool '", call.name, "'");
    }
    return denied;
}

fn agent_run_turn<OnDelta, OnCancel, OnConfirm, OnEvent>(
    eco: Ecosystem&, session: Session&, provider_id_in: const u8[:], model_id_in: const u8[:],
    base_opts: ChatOpts&, auto_approve: bool, err_out: u8[>..]&) -> bool {
    var provider_id: u8[..64] = [];
    set_cap_str(provider_id, provider_id_in);
    var model_id: u8[..128] = [];
    set_cap_str(model_id, model_id_in);
    err_out.clear();
    var opts = base_opts;
    opts.tools_schema_json = if opts.tools_enabled { tools_schema_json() } else { "" };

    for step in 8 {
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
        if !provider_chat(eco, provider_id, model_id, session, opts, resp, OnDelta, OnCancel) {
            err_out.append(resp.error);
            if resp.cancelled && resp.content.len > 0 {
                session_add_msg(session, Role.Assistant, provider_id, model_id,
                                resp.content, resp.reasoning, "", "", "", "", "", "",
                                0, 0, resp.latency_ms);
            }
            return false;
        }

        session_add_msg(session, Role.Assistant, provider_id, model_id,
                        resp.content, resp.reasoning, resp.reasoning_raw_json,
                        "", "", resp.tool_calls_json, "", "",
                        resp.prompt_tokens, resp.completion_tokens, resp.latency_ms);

        if resp.tool_calls_json.len == 0 || !opts.tools_enabled {
            return true;
        }

        var calls: ToolCall[>..] = [];
        var args_arena: u8[>..] = [];
        if !tools_parse_calls(resp.tool_calls_json, calls, args_arena) || calls.len == 0 {
            return true;
        }

        var t_out: u8[>..] = [];
        for &c in calls {
            OnEvent("call", c.name, arena_get(args_arena, c.args));
            let denied = tools_execute(c, args_arena, auto_approve, t_out, OnConfirm);
            OnEvent(if denied { "denied" } else { "result" }, c.name, t_out);
            session_add_msg(session, Role.Tool, "local", "nyaswarm-tool",
                            t_out, "", "", "", "", "", c.id, c.name, 0, 0, 0);
        }
    }

    err_out.append("Max tool loop depth (8) reached");
    return true;
}
