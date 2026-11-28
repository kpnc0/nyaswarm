import std;
import os;
import json;
import nya_buf;
import nya_json;

enum Role {
    System,
    User,
    Assistant,
    Tool
}

fn role_str(r: Role) -> const u8[:] {
    match r {
        System => "system",
        User => "user",
        Assistant => "assistant",
        Tool => "tool",
    }
}

fn role_from_str(s: const u8[:]) -> Role {
    if s == "system" { return Role.System; }
    if s == "assistant" { return Role.Assistant; }
    if s == "tool" { return Role.Tool; }
    return Role.User;
}

struct Msg {
    id: i64 = 0,
    timestamp: u8[..32],
    role: Role = Role.User,
    provider: u8[..64],
    model: u8[..128],
    content: Span,
    reasoning: Span,
    reasoning_raw_json: Span,
    image_path: u8[..512],
    image_mime: u8[..64],
    tool_calls_json: Span,
    tool_call_id: u8[..128],
    tool_name: u8[..64],
    prompt_tokens: i64 = 0,
    completion_tokens: i64 = 0,
    latency_ms: i64 = 0
}

struct Session {
    session_id: u8[..64],
    dir_path: u8[..512],
    jsonl_path: u8[..1024],
    md_path: u8[..1024],
    active_provider: u8[..64],
    active_model: u8[..128],
    system_prompt: u8[>..]&,
    arena: u8[>..]&,
    msgs: Msg[>..]&,
    file_bytes: i64 = 0
}

struct SessionInfo {
    session_id: u8[..64],
    jsonl_path: u8[..1024],
    last_provider: u8[..64],
    last_model: u8[..128],
    updated_at: u8[..32],
    preview: u8[..96],
    msg_count: i64 = 0,
    file_bytes: i64 = 0
}

fn refresh_file_bytes(s: Session&) {
    var mtime: i64 = 0;
    var sz: i64 = 0;
    var isd: i32 = 0;
    var isr: i32 = 0;
    var isl: i32 = 0;
    if s.jsonl_path.len > 0 && posix_file_stat(s.jsonl_path, mtime, sz, isd, isr, isl) == 0 {
        s.file_bytes = sz;
    } else {
        s.file_bytes = 0;
    }
}

fn session_init(s: Session&, base_dir: const u8[:]) {
    let b = if base_dir.len > 0 { base_dir } else { ".nyaswarm" };
    s.dir_path.clear();
    format(s.dir_path, b, "/sessions");
    s.session_id.clear();
    s.jsonl_path.clear();
    s.md_path.clear();
    s.active_provider.clear();
    s.active_model.clear();
    s.system_prompt.clear();
    s.arena.clear();
    s.msgs.clear();
    s.file_bytes = 0;
}

fn serialize_meta_line(s: Session&, out: u8[>..]&) {
    var ts: u8[>..] = [];
    posix_now_iso(ts);
    out.append("{\"type\":\"meta\",\"timestamp\":");
    json::format_string(out, ts);
    out.append(",\"session_id\":");
    json::format_string(out, s.session_id);
    out.append(",\"provider\":");
    json::format_string(out, s.active_provider);
    out.append(",\"model\":");
    json::format_string(out, s.active_model);
    if s.system_prompt.len > 0 {
        out.append(",\"system_prompt\":");
        json::format_string(out, s.system_prompt);
    }
    out.push('}');
}

fn serialize_msg_line(s: Session&, m: Msg&, out: u8[>..]&) {
    format(out, "{\"type\":\"message\",\"id\":", m.id, ",\"timestamp\":");
    json::format_string(out, m.timestamp);
    out.append(",\"role\":");
    json::format_string(out, role_str(m.role));
    if m.provider.len > 0 {
        out.append(",\"provider\":");
        json::format_string(out, m.provider);
    }
    if m.model.len > 0 {
        out.append(",\"model\":");
        json::format_string(out, m.model);
    }
    out.append(",\"content\":");
    json::format_string(out, arena_get(s.arena, m.content));
    if m.reasoning.len > 0 {
        out.append(",\"reasoning\":");
        json::format_string(out, arena_get(s.arena, m.reasoning));
    }
    if m.reasoning_raw_json.len > 0 {
        out.append(",\"reasoning_raw\":");
        out.append(arena_get(s.arena, m.reasoning_raw_json));
    }
    if m.image_path.len > 0 {
        out.append(",\"image_path\":");
        json::format_string(out, m.image_path);
    }
    if m.image_mime.len > 0 {
        out.append(",\"image_mime\":");
        json::format_string(out, m.image_mime);
    }
    if m.tool_calls_json.len > 0 {
        out.append(",\"tool_calls\":");
        out.append(arena_get(s.arena, m.tool_calls_json));
    }
    if m.tool_call_id.len > 0 {
        out.append(",\"tool_call_id\":");
        json::format_string(out, m.tool_call_id);
    }
    if m.tool_name.len > 0 {
        out.append(",\"tool_name\":");
        json::format_string(out, m.tool_name);
    }
    if m.prompt_tokens > 0 || m.completion_tokens > 0 {
        format(out, ",\"prompt_tokens\":", m.prompt_tokens,
               ",\"completion_tokens\":", m.completion_tokens);
    }
    if m.latency_ms > 0 {
        format(out, ",\"latency_ms\":", m.latency_ms);
    }
    out.push('}');
}

fn append_jsonl_line(s: Session&, line: const u8[:]) -> bool {
    var full: u8[>..] = [];
    full.append(line);
    full.push('\n');
    let ok = append_file(s.jsonl_path, full);
    if ok { refresh_file_bytes(s); }
    return ok;
}

fn session_new(s: Session&, base_dir: const u8[:], session_id: const u8[:],
               provider: const u8[:], model: const u8[:], system_prompt: const u8[:]) -> bool {
    var bdir_c: u8[..512] = [];
    set_cap_str(bdir_c, base_dir);
    var sid_c: u8[..64] = [];
    set_cap_str(sid_c, session_id);
    var prov_c: u8[..64] = [];
    set_cap_str(prov_c, provider);
    var mod_c: u8[..128] = [];
    set_cap_str(mod_c, model);
    var sys_c: u8[>..] = [];
    if system_prompt.len > 0 { sys_c.append(system_prompt); }

    session_init(s, bdir_c);
    if !ensure_dir_recursive(s.dir_path) { return false; }

    if sid_c.len > 0 {
        set_cap_str(s.session_id, sid_c);
    } else {
        var stamp: u8[>..] = [];
        posix_now_stamp(stamp);
        set_cap_str(s.session_id, stamp);
    }
    s.jsonl_path.clear();
    format(s.jsonl_path, s.dir_path, "/", s.session_id, ".jsonl");
    s.md_path.clear();
    format(s.md_path, s.dir_path, "/", s.session_id, ".md");

    if sid_c.len == 0 {
        var suffix: i64 = 1;
        while file_exists(s.jsonl_path) && suffix < 100 {
            var stamp: u8[>..] = [];
            posix_now_stamp(stamp);
            s.session_id.clear();
            format(s.session_id, stamp, "-", suffix);
            suffix += 1;
            s.jsonl_path.clear();
            format(s.jsonl_path, s.dir_path, "/", s.session_id, ".jsonl");
            s.md_path.clear();
            format(s.md_path, s.dir_path, "/", s.session_id, ".md");
        }
    }

    set_cap_str(s.active_provider, if prov_c.len > 0 { prov_c[..] } else { "openrouter" });
    set_cap_str(s.active_model, if mod_c.len > 0 { mod_c[..] } else { "deepseek/deepseek-v4.1-flash-1017" });
    s.system_prompt.clear();
    if sys_c.len > 0 { s.system_prompt.append(sys_c); }

    var line: u8[>..] = [];
    serialize_meta_line(s, line);
    line.push('\n');
    let ok = write_file_atomic(s.jsonl_path, line);
    if ok { refresh_file_bytes(s); }
    return ok;
}

fn parse_session_line(s: Session&, line: const u8[:]) -> bool {
    var doc: json::Node[>..] = [];
    var dec: u8[>..] = [];
    let root, _ = json::parse(line, doc, dec);
    guard root else { return false; }
    let typ, has_type = j_get_str(root, "type");
    if !has_type { return true; }

    if typ == "meta" {
        let sid, ok_sid = j_get_str(root, "session_id");
        if ok_sid { set_cap_str(s.session_id, sid); }
        let prov, ok_p = j_get_str(root, "provider");
        if ok_p { set_cap_str(s.active_provider, prov); }
        let mod_id, ok_m = j_get_str(root, "model");
        if ok_m { set_cap_str(s.active_model, mod_id); }
        let sys, ok_sys = j_get_str(root, "system_prompt");
        if ok_sys {
            var tmp_sys: u8[>..] = [];
            tmp_sys.append(sys);
            s.system_prompt.clear();
            s.system_prompt.append(tmp_sys);
        }
    } else if typ == "switch" {
        let prov, ok_p = j_get_str(root, "to_provider");
        if ok_p { set_cap_str(s.active_provider, prov); }
        let mod_id, ok_m = j_get_str(root, "to_model");
        if ok_m { set_cap_str(s.active_model, mod_id); }
    } else if typ == "message" {
        var m = Msg { .. };
        m.id = j_get_i64(root, "id", s.msgs.len + 1);
        let ts, ok_ts = j_get_str(root, "timestamp");
        if ok_ts { set_cap_str(m.timestamp, ts); }
        let rstr, ok_r = j_get_str(root, "role");
        m.role = role_from_str(if ok_r { rstr } else { "user" });
        let prov, ok_p = j_get_str(root, "provider");
        if ok_p { set_cap_str(m.provider, prov); }
        let mod_id, ok_m = j_get_str(root, "model");
        if ok_m { set_cap_str(m.model, mod_id); }
        let content, ok_c = j_get_str(root, "content");
        if ok_c { m.content = arena_put(s.arena, content); }
        let reas, ok_re = j_get_str(root, "reasoning");
        if ok_re { m.reasoning = arena_put(s.arena, reas); }
        let imp, ok_ip = j_get_str(root, "image_path");
        if ok_ip { set_cap_str(m.image_path, imp); }
        let imm, ok_im = j_get_str(root, "image_mime");
        if ok_im { set_cap_str(m.image_mime, imm); }
        let tcid, ok_tcid = j_get_str(root, "tool_call_id");
        if ok_tcid { set_cap_str(m.tool_call_id, tcid); }
        let tn, ok_tn = j_get_str(root, "tool_name");
        if ok_tn { set_cap_str(m.tool_name, tn); }

        let rr = json::member(root, "reasoning_raw");
        if rr {
            var jb: u8[>..] = [];
            j_stringify(rr, jb, false, 0);
            m.reasoning_raw_json = arena_put(s.arena, jb);
        }
        let tc = json::member(root, "tool_calls");
        if tc {
            var tb: u8[>..] = [];
            j_stringify(tc, tb, false, 0);
            m.tool_calls_json = arena_put(s.arena, tb);
        }
        m.prompt_tokens = j_get_i64(root, "prompt_tokens", 0);
        m.completion_tokens = j_get_i64(root, "completion_tokens", 0);
        m.latency_ms = j_get_i64(root, "latency_ms", 0);
        s.msgs.push(m);
    }
    return true;
}

fn session_load_into_empty(s: Session&, base_dir: const u8[:], id_or_path: const u8[:]) -> bool {
    if id_or_path.len == 0 { return false; }
    let b = if base_dir.len > 0 { base_dir } else { ".nyaswarm" };
    s.dir_path.clear();
    format(s.dir_path, b, "/sessions");

    s.jsonl_path.clear();
    if contains(id_or_path, '/') || find(id_or_path, ".jsonl") >= 0 {
        set_cap_str(s.jsonl_path, id_or_path);
        var base = id_or_path;
        let sl = rfind(id_or_path, "/");
        if sl >= 0 { base = id_or_path[sl + 1..]; }
        let dot = find(base, ".jsonl");
        if dot >= 0 { base = base[..dot]; }
        set_cap_str(s.session_id, base);
    } else {
        set_cap_str(s.session_id, id_or_path);
        format(s.jsonl_path, s.dir_path, "/", s.session_id, ".jsonl");
    }
    s.md_path.clear();
    format(s.md_path, s.dir_path, "/", s.session_id, ".md");

    var raw: u8[>..] = [];
    if !read_file(s.jsonl_path, raw) { return false; }
    each_split(raw, '\n') { line_raw =>
        var line = line_raw;
        if line.len > 0 && line[line.len - 1] == '\r' {
            line = line[..line.len - 1];
        }
        if line.len > 0 { parse_session_line(s, line); }
    };
    refresh_file_bytes(s);
    return true;
}

fn session_load(s: Session&, base_dir: const u8[:], id_or_path: const u8[:]) -> bool {
    if id_or_path.len == 0 { return false; }
    var bdir_copy: u8[..512] = [];
    bdir_copy.append(if base_dir.len > 0 { base_dir } else { ".nyaswarm" });
    var path_copy: u8[..1024] = [];
    path_copy.append(id_or_path);
    session_init(s, bdir_copy);
    return session_load_into_empty(s, bdir_copy, path_copy);
}

fn session_add_msg(s: Session&, role: Role, provider: const u8[:], model: const u8[:],
                   content: const u8[:], reasoning: const u8[:] = "",
                   reasoning_raw_json: const u8[:] = "", image_path: const u8[:] = "",
                   image_mime: const u8[:] = "", tool_calls_json: const u8[:] = "",
                   tool_call_id: const u8[:] = "", tool_name: const u8[:] = "",
                   prompt_tokens: i64 = 0, completion_tokens: i64 = 0,
                   latency_ms: i64 = 0) -> bool {
    var m = Msg { .. };
    m.id = s.msgs.len + 1;
    var ts: u8[>..] = [];
    posix_now_iso(ts);
    set_cap_str(m.timestamp, ts);
    m.role = role;
    set_cap_str(m.provider, provider);
    set_cap_str(m.model, model);
    m.content = arena_put(s.arena, content);
    m.reasoning = arena_put(s.arena, reasoning);
    m.reasoning_raw_json = arena_put(s.arena, reasoning_raw_json);
    set_cap_str(m.image_path, image_path);
    set_cap_str(m.image_mime, image_mime);
    m.tool_calls_json = arena_put(s.arena, tool_calls_json);
    set_cap_str(m.tool_call_id, tool_call_id);
    set_cap_str(m.tool_name, tool_name);
    m.prompt_tokens = prompt_tokens;
    m.completion_tokens = completion_tokens;
    m.latency_ms = latency_ms;

    let idx = s.msgs.len;
    s.msgs.push(m);

    var line: u8[>..] = [];
    serialize_msg_line(s, s.msgs[idx], line);
    return append_jsonl_line(s, line);
}

fn session_record_switch(s: Session&, new_provider: const u8[:], new_model: const u8[:]) -> bool {
    var ts: u8[>..] = [];
    posix_now_iso(ts);
    var line: u8[>..] = [];
    line.append("{\"type\":\"switch\",\"timestamp\":");
    json::format_string(line, ts);
    line.append(",\"from_provider\":");
    json::format_string(line, s.active_provider);
    line.append(",\"from_model\":");
    json::format_string(line, s.active_model);
    line.append(",\"to_provider\":");
    json::format_string(line, new_provider);
    line.append(",\"to_model\":");
    json::format_string(line, new_model);
    line.push('}');

    set_cap_str(s.active_provider, new_provider);
    set_cap_str(s.active_model, new_model);
    return append_jsonl_line(s, line);
}

fn rewrite_full_session(s: Session&) -> bool {
    var all: u8[>..] = [];
    serialize_meta_line(s, all);
    all.push('\n');
    for i in s.msgs.len {
        s.msgs[i].id = i + 1;
        serialize_msg_line(s, s.msgs[i], all);
        all.push('\n');
    }
    let ok = write_file_atomic(s.jsonl_path, all);
    if ok { refresh_file_bytes(s); }
    return ok;
}

fn session_set_system_prompt(s: Session&, system_prompt: const u8[:]) -> bool {
    var sys_copy: u8[>..] = [];
    if system_prompt.len > 0 { sys_copy.append(system_prompt); }
    s.system_prompt.clear();
    if sys_copy.len > 0 { s.system_prompt.append(sys_copy); }
    return rewrite_full_session(s);
}

fn session_rewind(s: Session&, keep_count: i64) -> bool {
    if keep_count < 0 || keep_count > s.msgs.len { return false; }
    s.msgs.resize(keep_count);
    return rewrite_full_session(s);
}

fn session_fork(src: Session&, dst: Session&, new_id: const u8[:]) -> bool {
    let sl = rfind(src.dir_path, "/");
    let base = if sl >= 0 { src.dir_path[..sl] } else { ".nyaswarm" };
    if !session_new(dst, base, new_id, src.active_provider, src.active_model, src.system_prompt) {
        return false;
    }
    for i in src.msgs.len {
        let m = src.msgs[i];
        if !session_add_msg(
            dst, m.role, m.provider, m.model,
            arena_get(src.arena, m.content),
            arena_get(src.arena, m.reasoning),
            arena_get(src.arena, m.reasoning_raw_json),
            m.image_path, m.image_mime,
            arena_get(src.arena, m.tool_calls_json),
            m.tool_call_id, m.tool_name,
            m.prompt_tokens, m.completion_tokens, m.latency_ms
        ) {
            return false;
        }
    }
    return true;
}

fn session_export_md(s: Session&, out_path: const u8[:]) -> bool {
    let path = if out_path.len > 0 { out_path } else { s.md_path[..] };
    var md: u8[>..] = [];
    format(md, "# nyaswarm Session `", s.session_id, "`\n\n");
    format(md, "- **Active Provider**: `", s.active_provider, "`\n");
    format(md, "- **Active Model**: `", s.active_model, "`\n");
    format(md, "- **Source JSONL**: `", s.jsonl_path, "`\n");
    format(md, "- **Messages**: ", s.msgs.len, "\n\n");
    if s.system_prompt.len > 0 {
        format(md, "## System Prompt\n\n", s.system_prompt, "\n\n");
    }
    md.append("---\n\n");
    for i in s.msgs.len {
        let m = s.msgs[i];
        format(md, "### #", m.id, " `", role_str(m.role), "`");
        if m.provider.len > 0 && m.model.len > 0 {
            format(md, " (", m.provider, " / ", m.model, ")");
        }
        if m.timestamp.len > 0 { format(md, " · ", m.timestamp); }
        md.append("\n\n");
        if m.image_path.len > 0 {
            let mime = if m.image_mime.len > 0 { m.image_mime[..] } else { "image" };
            format(md, "> Attached image: `", m.image_path, "` (", mime, ")\n\n");
        }
        let reas = arena_get(s.arena, m.reasoning);
        if reas.len > 0 {
            md.append("<details><summary>Reasoning</summary>\n\n");
            md.append(reas);
            md.append("\n\n</details>\n\n");
        }
        let tcs = arena_get(s.arena, m.tool_calls_json);
        if tcs.len > 0 {
            format(md, "**Tool Calls:**\n```json\n", tcs, "\n```\n\n");
        }
        if m.tool_name.len > 0 {
            format(md, "**Tool Result (`", m.tool_name, "`):**\n\n");
        }
        let content = arena_get(s.arena, m.content);
        if content.len > 0 {
            md.append(content);
            md.append("\n\n");
        }
    }
    return write_file_atomic(path, md);
}

fn session_list(base_dir: const u8[:]) -> SessionInfo[>..] {
    var arr: SessionInfo[>..] = [];
    let b = if base_dir.len > 0 { base_dir } else { ".nyaswarm" };
    let dir = str(b, "/sessions");
    var names: u8[>..] = [];
    if !list_dir(dir, names) { return arr; }

    each_split(names, '\n') { name =>
        if name.len > 6 && ends_with(name, ".jsonl") {
            var info = SessionInfo { .. };
            set_cap_str(info.session_id, name[..name.len - 6]);
            format(info.jsonl_path, dir, "/", name);

            var tmp_sys: u8[>..] = [];
            var tmp_arena: u8[>..] = [];
            var tmp_msgs: Msg[>..] = [];
            var tmp = Session { system_prompt: tmp_sys, arena: tmp_arena, msgs: tmp_msgs, .. };
            if session_load_into_empty(tmp, b, info.jsonl_path) {
                set_cap_str(info.last_provider, tmp.active_provider);
                set_cap_str(info.last_model, tmp.active_model);
                info.msg_count = tmp.msgs.len;
                info.file_bytes = tmp.file_bytes;
                for i in tmp.msgs.len {
                    let m = tmp.msgs[i];
                    if m.timestamp.len > 0 { set_cap_str(info.updated_at, m.timestamp); }
                    let is_user = match m.role { User => true, _ => false };
                    if info.preview.len == 0 && is_user {
                        let c = arena_get(tmp.arena, m.content);
                        let take = min(c.len, info.preview.cap);
                        for k in take {
                            let ch = c[k];
                            info.preview.push(if ch == '\n' || ch == '\r' { ' ' } else { ch });
                        }
                    }
                }
            }
            arr.push(info);
        }
    };

    sort(arr) { a, b => compare(a.session_id, b.session_id) > 0 };
    return arr;
}
