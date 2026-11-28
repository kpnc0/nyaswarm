import std;
import os;
import json;
import base64;
import nya_buf;
import nya_json;
import nya_store;
import nya_config;

enum DeltaKind {
    Content,
    Reasoning,
    Status
}

struct ChatResponse {
    content: u8[>..]&,
    reasoning: u8[>..]&,
    reasoning_raw_json: u8[>..]&,
    tool_calls_json: u8[>..]&,
    prompt_tokens: i64 = 0,
    completion_tokens: i64 = 0,
    latency_ms: i64 = 0,
    http_status: i64 = 0,
    cancelled: bool = false,
    error: u8[..512]
}

struct ChatOpts {
    stream: bool = true,
    reasoning: bool = true,
    tools_enabled: bool = true,
    temperature: f64 = -1.0,
    max_tokens: i64 = 0,
    tools_schema_json: const u8[:] = ""
}

struct HttpResult {
    http_status: i64 = 0,
    cancelled: bool = false,
    error: u8[..512],
    body: u8[>..]&
}

fn chat_response_reset(r: ChatResponse&) {
    r.content.clear();
    r.reasoning.clear();
    r.reasoning_raw_json.clear();
    r.tool_calls_json.clear();
    r.prompt_tokens = 0;
    r.completion_tokens = 0;
    r.latency_ms = 0;
    r.http_status = 0;
    r.cancelled = false;
    r.error.clear();
}

fn append_cfg_escaped(out: u8[>..]&, key: const u8[:], val: const u8[:]) {
    format(out, key, " = \"");
    for c in val {
        if c == '\\' || c == '"' { out.push('\\'); }
        if c == '\n' || c == '\r' { continue; }
        out.push(c);
    }
    out.append("\"\n");
}

fn http_request<OnLine, OnCancel>(method: const u8[:], url: const u8[:],
                                  auth_header: const u8[:], auth_value: const u8[:],
                                  extra_prov: ProviderCfg?, accept_hdr: const u8[:],
                                  req_body: const u8[:], has_body: bool,
                                  use_line_cb: bool, res: HttpResult&) -> bool {
    res.http_status = 0;
    res.cancelled = false;
    res.error.clear();
    if url.len == 0 { return false; }

    var cfg: u8[>..] = [];
    append_cfg_escaped(cfg, "url", url);
    append_cfg_escaped(cfg, "request", if method.len > 0 { method } else { "GET" });
    if auth_header.len > 0 && auth_value.len > 0 {
        let auth = str(auth_header, ": ", auth_value);
        append_cfg_escaped(cfg, "header", auth);
    }
    append_cfg_escaped(cfg, "header", "Content-Type: application/json");
    if accept_hdr.len > 0 {
        let acc = str("Accept: ", accept_hdr);
        append_cfg_escaped(cfg, "header", acc);
    }
    if extra_prov {
        for i in extra_prov.extra_header_count {
            if extra_prov.extra_header_keys[i].len > 0 && extra_prov.extra_header_vals[i].len > 0 {
                let eh = str(extra_prov.extra_header_keys[i], ": ", extra_prov.extra_header_vals[i]);
                append_cfg_escaped(cfg, "header", eh);
            }
        }
    }

    let handle = posix_curl_start(cfg, req_body, if has_body { 1 } else { 0 });
    if handle < 0 {
        set_cap_str(res.error, "failed to launch curl subprocess");
        return false;
    }

    var line_buf: u8[>..] = [];
    loop {
        if OnCancel() {
            res.cancelled = true;
            posix_curl_cancel(handle);
            break;
        }
        line_buf.clear();
        let pr = posix_curl_poll(handle, 40, line_buf, res.body);
        if pr == 1 {
            if starts_with(line_buf, "__NYA_HTTP_CODE__:") {
                let code, ok = parse_int(trim(line_buf[18..]));
                if ok { res.http_status = code; }
            } else if use_line_cb {
                OnLine(line_buf);
            }
        } else if pr == 2 || pr < 0 {
            break;
        }
    }

    var curl_err: u8[>..] = [];
    let exit_code = posix_curl_finish(handle, curl_err);

    // Strip __NYA_HTTP_CODE__:NNN marker from res.body if present
    let marker_pos = find(res.body, "__NYA_HTTP_CODE__:");
    if marker_pos >= 0 {
        if res.http_status == 0 {
            var end_pos = marker_pos + 18;
            while end_pos < res.body.len && res.body[end_pos] >= '0' && res.body[end_pos] <= '9' {
                end_pos += 1;
            }
            let code, ok = parse_int(res.body[marker_pos + 18 .. end_pos]);
            if ok { res.http_status = code; }
        }
        var cut = marker_pos;
        while cut > 0 && (res.body[cut - 1] == '\n' || res.body[cut - 1] == '\r') {
            cut -= 1;
        }
        res.body.resize(cut);
    }

    if !res.cancelled && exit_code != 0 && res.http_status == 0 {
        if curl_err.len > 0 {
            let msg = str("curl error (", exit_code, "): ", curl_err);
            set_cap_str(res.error, msg);
        } else {
            let msg = str("curl exited with status ", exit_code);
            set_cap_str(res.error, msg);
        }
    } else if !res.cancelled && curl_err.len > 0 && res.http_status == 0 {
        set_cap_str(res.error, curl_err);
    }

    return res.error.len == 0 && !res.cancelled;
}

fn provider_requires_key(eco: Ecosystem&, provider_id: const u8[:], prov: ProviderCfg?,
                         missing_hint: u8[>..]&) -> bool {
    missing_hint.clear();
    for e in eco.api_keys {
        if strcasecmp_ascii(e.provider_id, provider_id) == 0 {
            let raw = e.api_key_raw[..];
            if raw.len > 0 && raw[0] == '$' {
                format(missing_hint, "env var ", raw[1..], " (from ", eco.base_dir, "/api.json)");
                return true;
            }
            if starts_with(raw, "env:") {
                format(missing_hint, "env var ", raw[4..], " (from ", eco.base_dir, "/api.json)");
                return true;
            }
            if raw.len == 0 { return false; }
            return true;
        }
    }
    if prov && prov.env_key.len > 0 {
        missing_hint.append(prov.env_key);
        return true;
    }
    return false;
}

fn build_auth_value(prefix: const u8[:], key: const u8[:], out: u8[>..]&) {
    out.clear();
    if key.len > 0 {
        if prefix.len > 0 { out.append(prefix); }
        out.append(key);
    }
}

fn noop_line(line: const u8[:]) {}
fn noop_cancel() -> bool { return false; }

fn catalog_refresh_provider(eco: Ecosystem&, provider_id: const u8[:], err_out: u8[>..]&) -> bool {
    err_out.clear();
    let prov = ecosystem_find_provider(eco, provider_id);
    if !prov || prov.models_url.len == 0 {
        format(err_out, "Provider '", provider_id, "' has no models_url");
        return false;
    }
    var key: u8[>..] = [];
    var auth_hdr: u8[>..] = [];
    var auth_prefix: u8[>..] = [];
    let has_key = ecosystem_resolve_api_key(eco, provider_id, key, auth_hdr, auth_prefix);
    var hint: u8[>..] = [];
    if !has_key && provider_requires_key(eco, provider_id, prov, hint) {
        format(err_out, "Missing API key (", hint, ")");
        return false;
    }
    var auth_val: u8[>..] = [];
    build_auth_value(auth_prefix, key, auth_val);

    var rbody: u8[>..] = [];
    var hres = HttpResult { body: rbody, .. };
    let ok = http_request("GET", prov.models_url, auth_hdr, auth_val, prov,
                          "application/json", "", false, false, hres, noop_line, noop_cancel);
    if !ok || hres.http_status >= 400 {
        if hres.error.len > 0 { err_out.append(hres.error); }
        else { err_out.append("HTTP error fetching models"); }
        return false;
    }

    var doc: json::Node[>..] = [];
    var dec: u8[>..] = [];
    let root, jerr = json::parse(hres.body, doc, dec);
    guard root else {
        format(err_out, "JSON parse error: ", jerr);
        return false;
    }

    let data = json::member(root, "data");
    if data && j_is_array(data) {
        var cur = data.first;
        while cur {
            let id, has_id = j_get_str(cur, "id");
            if has_id && id.len > 0 &&
               find(id, "whisper") < 0 && find(id, "orpheus") < 0 && find(id, "prompt-guard") < 0 {
                var mc = ModelCfg { .. };
                set_cap_str(mc.provider_id, prov.id);
                set_cap_str(mc.id, id);
                let name, has_n = j_get_str(cur, "name");
                set_cap_str(mc.name, if has_n && name.len > 0 { name } else { id });
                mc.stream = prov.default_stream;
                mc.tools = prov.default_tools;
                mc.reasoning = prov.default_reasoning;
                set_cap_str(mc.reasoning_mode, prov.reasoning_mode);
                set_cap_str(mc.reasoning_effort, prov.reasoning_effort);
                mc.preserve_reasoning_details = prov.preserve_reasoning_details;
                mc.temperature = prov.default_temperature;
                mc.top_p = prov.default_top_p;
                mc.max_tokens = prov.default_max_tokens;
                mc.from_live_api = true;

                let in_mod = json::member(cur, "input_modalities");
                if in_mod && j_is_array(in_mod) {
                    var mv = in_mod.first;
                    while mv {
                        let ms, mok = json::as_string(mv);
                        if mok && ms == "image" { mc.vision = true; }
                        mv .= mv.next;
                    }
                }
                let feats = json::member(cur, "supported_features");
                if feats && j_is_array(feats) {
                    var has_tools = false;
                    var has_reas = false;
                    var fv = feats.first;
                    while fv {
                        let fs, fok = json::as_string(fv);
                        if fok {
                            if fs == "tools" { has_tools = true; }
                            if fs == "reasoning" { has_reas = true; }
                        }
                        fv .= fv.next;
                    }
                    mc.tools = has_tools;
                    mc.reasoning = has_reas;
                }
                upsert_model(eco, mc);
            }
            cur .= cur.next;
        }
    }
    return true;
}

struct EffCfg {
    eff_stream: bool = true,
    eff_tools: bool = true,
    eff_reasoning: bool = true,
    reasoning_mode: u8[..32],
    reasoning_effort: u8[..32],
    preserve_reasoning_details: bool = false,
    temperature: f64 = -1.0,
    top_p: f64 = -1.0,
    max_tokens: i64 = 0,
    extra_body: Span
}

fn resolve_eff_cfg(prov: ProviderCfg?, mcfg: ModelCfg?, opts: ChatOpts&) -> EffCfg {
    var eff = EffCfg { .. };
    let m_stream = if mcfg { mcfg.stream } else if prov { prov.default_stream } else { true };
    let m_tools = if mcfg { mcfg.tools } else if prov { prov.default_tools } else { true };
    let m_reas = if mcfg { mcfg.reasoning } else if prov { prov.default_reasoning } else { true };

    eff.eff_stream = opts.stream && m_stream;
    eff.eff_tools = opts.tools_enabled && m_tools;
    eff.eff_reasoning = opts.reasoning && m_reas;

    if mcfg && mcfg.reasoning_mode.len > 0 { set_cap_str(eff.reasoning_mode, mcfg.reasoning_mode); }
    else if prov && prov.reasoning_mode.len > 0 { set_cap_str(eff.reasoning_mode, prov.reasoning_mode); }
    else { set_cap_str(eff.reasoning_mode, "none"); }

    if mcfg && mcfg.reasoning_effort.len > 0 { set_cap_str(eff.reasoning_effort, mcfg.reasoning_effort); }
    else if prov && prov.reasoning_effort.len > 0 { set_cap_str(eff.reasoning_effort, prov.reasoning_effort); }
    else { set_cap_str(eff.reasoning_effort, "high"); }

    eff.preserve_reasoning_details = if mcfg {
        mcfg.preserve_reasoning_details
    } else if prov {
        prov.preserve_reasoning_details
    } else {
        false
    };

    eff.temperature = if mcfg && mcfg.temperature >= 0.0 {
        mcfg.temperature
    } else if prov && prov.default_temperature >= 0.0 {
        prov.default_temperature
    } else {
        opts.temperature
    };
    eff.top_p = if mcfg && mcfg.top_p >= 0.0 {
        mcfg.top_p
    } else if prov {
        prov.default_top_p
    } else {
        -1.0
    };
    eff.max_tokens = if mcfg && mcfg.max_tokens > 0 {
        mcfg.max_tokens
    } else if prov && prov.default_max_tokens > 0 {
        prov.default_max_tokens
    } else {
        opts.max_tokens
    };
    if mcfg { eff.extra_body = mcfg.extra_body; }
    return eff;
}

fn append_extra_body_fields(out: u8[>..]&, extra_obj_json: const u8[:]) {
    let lb = find(extra_obj_json, "{");
    let rb = rfind(extra_obj_json, "}");
    if lb < 0 || rb <= lb + 1 { return; }
    let inner = trim(extra_obj_json[lb + 1 .. rb]);
    if inner.len > 0 {
        out.push(',');
        out.append(inner);
    }
}

fn build_embeddings_payload(eco: Ecosystem&, model: const u8[:], session: Session&,
                            eff: EffCfg&, out: u8[>..]&) {
    var last_idx: i64 = -1;
    var i = session.msgs.len - 1;
    while i >= 0 {
        let is_u = match session.msgs[i].role { User => true, _ => false };
        if is_u { last_idx = i; break; }
        i -= 1;
    }
    var inp: u8[>..] = [];
    if last_idx >= 0 {
        let m = session.msgs[last_idx];
        inp.append(arena_get(session.arena, m.content));
        if m.image_path.len > 0 {
            var img_bytes: u8[>..] = [];
            if read_file(m.image_path, img_bytes) {
                var mime = if m.image_mime.len > 0 { m.image_mime[..] } else { guess_image_mime(m.image_path) };
                if mime.len == 0 { mime = "image/png"; }
                if inp.len > 0 { inp.push(' '); }
                format(inp, "data:", mime, ";base64,");
                base64::encode(inp, img_bytes);
            }
        }
    }
    out.clear();
    out.append("{\"model\":");
    json::format_string(out, model);
    out.append(",\"input\":[");
    json::format_string(out, inp);
    out.push(']');
    if eff.extra_body.len > 0 {
        append_extra_body_fields(out, arena_get(eco.arena, eff.extra_body));
    }
    out.push('}');
}

fn build_chat_payload(eco: Ecosystem&, model: const u8[:], session: Session&,
                      opts: ChatOpts&, eff: EffCfg&, out: u8[>..]&) {
    out.clear();
    out.append("{\"model\":");
    json::format_string(out, model);
    out.append(",\"messages\":[");

    var need_comma = false;
    if session.system_prompt.len > 0 {
        out.append("{\"role\":\"system\",\"content\":");
        json::format_string(out, session.system_prompt);
        out.push('}');
        need_comma = true;
    }

    for m in session.msgs {
        if need_comma { out.push(','); }
        need_comma = true;
        out.append("{\"role\":");
        json::format_string(out, role_str(m.role));

        let is_user = match m.role { User => true, _ => false };
        let is_asst = match m.role { Assistant => true, _ => false };
        let is_tool = match m.role { Tool => true, _ => false };
        let content = arena_get(session.arena, m.content);

        if is_user && m.image_path.len > 0 {
            var img_bytes: u8[>..] = [];
            if read_file(m.image_path, img_bytes) {
                var mime = if m.image_mime.len > 0 { m.image_mime[..] } else { guess_image_mime(m.image_path) };
                if mime.len == 0 { mime = "image/png"; }
                out.append(",\"content\":[{\"type\":\"text\",\"text\":");
                json::format_string(out, content);
                format(out, "},{\"type\":\"image_url\",\"image_url\":{\"url\":\"data:", mime, ";base64,");
                base64::encode(out, img_bytes);
                out.append("\"}}]");
            } else {
                out.append(",\"content\":");
                json::format_string(out, content);
            }
        } else {
            out.append(",\"content\":");
            if is_asst && content.len == 0 && m.tool_calls_json.len > 0 {
                out.append("null");
            } else {
                json::format_string(out, content);
            }
        }

        if is_asst && eff.preserve_reasoning_details && m.reasoning_raw_json.len > 0 {
            format(out, ",\"reasoning_details\":", arena_get(session.arena, m.reasoning_raw_json));
        }
        if is_asst && m.tool_calls_json.len > 0 {
            format(out, ",\"tool_calls\":", arena_get(session.arena, m.tool_calls_json));
        }
        if is_tool && m.tool_call_id.len > 0 {
            out.append(",\"tool_call_id\":");
            json::format_string(out, m.tool_call_id);
        }
        out.push('}');
    }

    out.push(']');
    format(out, ",\"stream\":", if eff.eff_stream { "true" } else { "false" });
    if eff.temperature >= 0.0 {
        out.append(",\"temperature\":");
        format_f64_2(out, eff.temperature);
    }
    if eff.top_p >= 0.0 {
        out.append(",\"top_p\":");
        format_f64_2(out, eff.top_p);
    }
    if eff.max_tokens > 0 {
        format(out, ",\"max_tokens\":", eff.max_tokens);
    }
    if eff.eff_reasoning {
        if eff.reasoning_mode == "openrouter_object" {
            out.append(",\"reasoning\":{\"enabled\":true}");
        } else if eff.reasoning_mode == "reasoning_effort" {
            out.append(",\"reasoning_effort\":");
            json::format_string(out, eff.reasoning_effort);
        }
    }
    if eff.eff_tools && opts.tools_schema_json.len > 0 {
        format(out, ",\"tools\":", opts.tools_schema_json);
    }
    if eff.extra_body.len > 0 {
        append_extra_body_fields(out, arena_get(eco.arena, eff.extra_body));
    }
    out.push('}');
}

struct TcChunk {
    tc_idx: i64 = 0,
    text: Span
}

struct SseCtx {
    content: u8[>..]&,
    reasoning: u8[>..]&,
    tc_ids: u8[..128][32],
    tc_names: u8[..128][32],
    tc_count: i64 = 0,
    tc_chunks: TcChunk[>..]&,
    tc_arena: u8[>..]&,
    prompt_tokens: i64 = 0,
    completion_tokens: i64 = 0,
    saw_sse: bool = false,
    api_err: u8[..512]
}

fn extract_reasoning_details_text<OnDelta>(rd: json::Node?, out: u8[>..]&, emit_delta: bool) {
    guard rd else { return; }
    match rd.val {
        Str s => {
            if s.s.len > 0 {
                out.append(s.s);
                if emit_delta { OnDelta(DeltaKind.Reasoning, s.s); }
            }
        },
        Arr => {
            var cur = rd.first;
            while cur {
                var txt, ok = j_get_str(cur, "text");
                if !ok || txt.len == 0 { txt, ok = j_get_str(cur, "summary"); }
                if ok && txt.len > 0 {
                    out.append(txt);
                    if emit_delta { OnDelta(DeltaKind.Reasoning, txt); }
                }
                cur .= cur.next;
            }
        },
        Obj => {
            var txt, ok = j_get_str(rd, "text");
            if !ok || txt.len == 0 { txt, ok = j_get_str(rd, "summary"); }
            if ok && txt.len > 0 {
                out.append(txt);
                if emit_delta { OnDelta(DeltaKind.Reasoning, txt); }
            }
        },
        _ => {},
    }
}

fn merge_tool_calls(sc: SseCtx&, tc_arr: json::Node?) {
    if !tc_arr || !j_is_array(tc_arr) { return; }
    var item = tc_arr.first;
    var i: i64 = 0;
    while item {
        let idx = j_get_i64(item, "index", i);
        if idx >= 0 && idx < 32 {
            if idx >= sc.tc_count { sc.tc_count = idx + 1; }
            let id, has_id = j_get_str(item, "id");
            if has_id && id.len > 0 { set_cap_str(sc.tc_ids[idx], id); }
            let fn_obj = json::member(item, "function");
            if fn_obj {
                let fname, has_fn = j_get_str(fn_obj, "name");
                if has_fn && fname.len > 0 { set_cap_str(sc.tc_names[idx], fname); }
                let fargs, has_fa = j_get_str(fn_obj, "arguments");
                if has_fa && fargs.len > 0 {
                    let sp = arena_put(sc.tc_arena, fargs);
                    sc.tc_chunks.push(TcChunk { tc_idx: idx, text: sp });
                }
            }
        }
        i += 1;
        item .= item.next;
    }
}

fn handle_sse_line<OnDelta>(sc: SseCtx&, line: const u8[:]) {
    if line.len == 0 || line[0] == ':' { return; }
    var json_str = line;
    if starts_with(line, "data:") {
        sc.saw_sse = true;
        json_str = trim_start(line[5..]);
        if json_str == "[DONE]" { return; }
    } else if line[0] != '{' {
        return;
    }

    var doc: json::Node[>..] = [];
    var dec: u8[>..] = [];
    let root, _ = json::parse(json_str, doc, dec);
    guard root else { return; }

    let err_obj = json::member(root, "error");
    if err_obj {
        let emsg, has_em = j_get_str(err_obj, "message");
        if has_em { set_cap_str(sc.api_err, emsg); }
    }

    let usage = json::member(root, "usage");
    if usage {
        let pt = j_get_i64(usage, "prompt_tokens", 0);
        let ct = j_get_i64(usage, "completion_tokens", 0);
        if pt > 0 { sc.prompt_tokens = pt; }
        if ct > 0 { sc.completion_tokens = ct; }
    }

    let choices = json::member(root, "choices");
    let c0 = j_arr_get(choices, 0);
    if c0 {
        var delta: json::Node? = json::member(c0, "delta");
        if !delta { delta .= json::member(c0, "message"); }
        if delta {
            var rtxt, has_r = j_get_str(delta, "reasoning");
            if !has_r { rtxt, has_r = j_get_str(delta, "reasoning_content"); }
            if has_r && rtxt.len > 0 {
                sc.reasoning.append(rtxt);
                OnDelta(DeltaKind.Reasoning, rtxt);
            }
            let rd = json::member(delta, "reasoning_details");
            if rd { extract_reasoning_details_text(rd, sc.reasoning, true, OnDelta); }

            let ctxt, has_c = j_get_str(delta, "content");
            if has_c && ctxt.len > 0 {
                sc.content.append(ctxt);
                OnDelta(DeltaKind.Content, ctxt);
            }

            let tcs = json::member(delta, "tool_calls");
            if tcs { merge_tool_calls(sc, tcs); }
        }
    }
}

fn serialize_accumulated_tool_calls(sc: SseCtx&, out: u8[>..]&) {
    out.clear();
    if sc.tc_count == 0 { return; }
    out.push('[');
    var first = true;
    for i in sc.tc_count {
        if sc.tc_names[i].len == 0 { continue; }
        if !first { out.push(','); }
        first = false;
        out.append("{\"id\":");
        if sc.tc_ids[i].len > 0 {
            json::format_string(out, sc.tc_ids[i]);
        } else {
            let fid = str("call_", i + 1);
            json::format_string(out, fid);
        }
        out.append(",\"type\":\"function\",\"function\":{\"name\":");
        json::format_string(out, sc.tc_names[i]);
        out.append(",\"arguments\":");
        var args_acc: u8[>..] = [];
        for ch in sc.tc_chunks {
            if ch.tc_idx == i { args_acc.append(arena_get(sc.tc_arena, ch.text)); }
        }
        json::format_string(out, if args_acc.len > 0 { args_acc[..] } else { "{}" });
        out.append("}}");
    }
    out.push(']');
    if first { out.clear(); }
}

fn provider_chat<OnDelta, OnCancel>(eco: Ecosystem&, provider_id_in: const u8[:],
                                   model_id_in: const u8[:], session: Session&,
                                   opts: ChatOpts&, out: ChatResponse&) -> bool {
    var provider_id: u8[..64] = [];
    set_cap_str(provider_id, provider_id_in);
    var model_id: u8[..128] = [];
    set_cap_str(model_id, model_id_in);
    chat_response_reset(out);
    let prov = ecosystem_find_provider(eco, provider_id);
    let mcfg = ecosystem_find_model(eco, model_id, provider_id);

    var chat_url: u8[>..] = [];
    if mcfg && mcfg.chat_url.len > 0 { chat_url.append(mcfg.chat_url); }
    else if prov && prov.chat_url.len > 0 { chat_url.append(prov.chat_url); }
    if chat_url.len == 0 {
        let msg = str("No chat_url configured for provider '", provider_id,
                      "' (check ", eco.base_dir, "/providers/*.json)");
        set_cap_str(out.error, msg);
        return false;
    }

    var key: u8[>..] = [];
    var auth_hdr: u8[>..] = [];
    var auth_prefix: u8[>..] = [];
    let has_key = ecosystem_resolve_api_key(eco, provider_id, key, auth_hdr, auth_prefix);
    var hint: u8[>..] = [];
    if !has_key && provider_requires_key(eco, provider_id, prov, hint) {
        let msg = str("Missing API key for '", provider_id, "': set ", hint);
        set_cap_str(out.error, msg);
        return false;
    }

    var eff = resolve_eff_cfg(prov, mcfg, opts);
    let is_embed = mcfg && mcfg.api_type == "embeddings";
    if is_embed { eff.eff_stream = false; }

    var payload: u8[>..] = [];
    if is_embed { build_embeddings_payload(eco, model_id, session, eff, payload); }
    else { build_chat_payload(eco, model_id, session, opts, eff, payload); }

    var auth_val: u8[>..] = [];
    build_auth_value(auth_prefix, key, auth_val);

    var sc_content: u8[>..] = [];
    var sc_reas: u8[>..] = [];
    var sc_chunks: TcChunk[>..] = [];
    var sc_arena: u8[>..] = [];
    var sc = SseCtx {
        content: sc_content,
        reasoning: sc_reas,
        tc_chunks: sc_chunks,
        tc_arena: sc_arena,
        ..
    };

    let t0 = clock_ns();
    var hbody: u8[>..] = [];
    var hres = HttpResult { body: hbody, .. };
    let accept = if eff.eff_stream { "text/event-stream" } else { "application/json" };
    fn sse_cb(line: const u8[:]) { handle_sse_line(sc, line, OnDelta); }

    let hok = http_request("POST", chat_url, auth_hdr, auth_val, prov, accept,
                           payload, true, eff.eff_stream, hres, sse_cb, OnCancel);
    out.latency_ms = (clock_ns() - t0) / 1000000;
    out.http_status = hres.http_status;
    out.cancelled = hres.cancelled;

    if hres.cancelled {
        set_cap_str(out.error, "Request cancelled by user");
        if sc.content.len > 0 { out.content.append(sc.content); }
        if sc.reasoning.len > 0 { out.reasoning.append(sc.reasoning); }
        return false;
    }

    if !hok || hres.http_status >= 400 {
        if sc.api_err.len > 0 {
            let msg = str("HTTP ", hres.http_status, ": ", sc.api_err);
            set_cap_str(out.error, msg);
        } else if hres.body.len > 0 {
            var doc: json::Node[>..] = [];
            var dec: u8[>..] = [];
            let er, _ = json::parse(hres.body, doc, dec);
            var emsg_buf: u8[>..] = [];
            if er {
                let m1, ok1 = j_get_str(json::member(er, "error"), "message");
                if ok1 { emsg_buf.append(m1); }
                else {
                    let m2, ok2 = j_get_str(er, "message");
                    if ok2 { emsg_buf.append(m2); }
                }
            }
            if emsg_buf.len > 0 {
                let msg = str("HTTP ", hres.http_status, ": ", emsg_buf);
                set_cap_str(out.error, msg);
            } else {
                let msg = str("HTTP ", hres.http_status, ": ",
                              hres.body[..min(hres.body.len, 320)]);
                set_cap_str(out.error, msg);
            }
        } else if hres.error.len > 0 {
            set_cap_str(out.error, hres.error);
        } else {
            set_cap_str(out.error, "HTTP request failed");
        }
        return false;
    }

    if !eff.eff_stream || !sc.saw_sse {
        var doc: json::Node[>..] = [];
        var dec: u8[>..] = [];
        let root, jerr = json::parse(hres.body, doc, dec);
        guard root else {
            let msg = str("Failed to parse JSON response: ", jerr);
            set_cap_str(out.error, msg);
            return false;
        }
        let err_obj = json::member(root, "error");
        if err_obj {
            let emsg, has_em = j_get_str(err_obj, "message");
            set_cap_str(out.error, if has_em { emsg } else { "Provider API error" });
            return false;
        }
        let usage = json::member(root, "usage");
        if usage {
            out.prompt_tokens = j_get_i64(usage, "prompt_tokens", j_get_i64(usage, "total_tokens", 0));
            out.completion_tokens = j_get_i64(usage, "completion_tokens", 0);
        }
        if is_embed {
            let data = json::member(root, "data");
            let d0 = j_arr_get(data, 0);
            let emb = json::member(d0, "embedding");
            let dim = j_arr_len(emb);
            format(out.content, "Embedding vector (dim=", dim, "): [");
            if emb {
                var cur = emb.first;
                var k: i64 = 0;
                while cur && k < 6 {
                    if k > 0 { out.content.append(", "); }
                    let fv, fok = json::as_f64(cur);
                    format_f64_5(out.content, if fok { fv } else { 0.0 });
                    k += 1;
                    cur .= cur.next;
                }
            }
            if dim > 6 { out.content.append(", ..."); }
            out.content.push(']');
            if opts.stream { OnDelta(DeltaKind.Content, out.content); }
            return true;
        }
        let choices = json::member(root, "choices");
        let c0 = j_arr_get(choices, 0);
        let msg = json::member(c0, "message");
        if msg {
            let ctxt, has_c = j_get_str(msg, "content");
            if has_c {
                out.content.append(ctxt);
                if eff.eff_stream { OnDelta(DeltaKind.Content, ctxt); }
            }
            var rtxt, has_r = j_get_str(msg, "reasoning");
            if !has_r { rtxt, has_r = j_get_str(msg, "reasoning_content"); }
            let rd = json::member(msg, "reasoning_details");
            if has_r && rtxt.len > 0 {
                out.reasoning.append(rtxt);
            } else if rd {
                extract_reasoning_details_text(rd, out.reasoning, false, OnDelta);
            }
            if rd {
                assert(rd);
                j_stringify(rd, out.reasoning_raw_json, false, 0);
            }
            let tcs = json::member(msg, "tool_calls");
            if tcs && j_is_array(tcs) && j_arr_len(tcs) > 0 {
                assert(tcs);
                j_stringify(tcs, out.tool_calls_json, false, 0);
            }
        }
    } else {
        out.content.append(sc.content);
        if sc.reasoning.len > 0 { out.reasoning.append(sc.reasoning); }
        serialize_accumulated_tool_calls(sc, out.tool_calls_json);
        out.prompt_tokens = sc.prompt_tokens;
        out.completion_tokens = sc.completion_tokens;
    }
    return out.error.len == 0 && !out.cancelled;
}
