import std;
import os;
import nya_buf;
import nya_store;
import nya_config;
import nya_provider;
import nya_tools;

// Pink TrueColor Palette ("Sakura Berry")
let C_RESET    = "\x1b[0m";
let C_BOLD     = "\x1b[1m";
let C_DIM      = "\x1b[2m";
let C_ITALIC   = "\x1b[3m";
let C_HOT_PINK = "\x1b[38;2;255;105;180m";
let C_SAKURA   = "\x1b[38;2;255;148;200m";
let C_BERRY    = "\x1b[38;2;255;46;147m";
let C_BLUSH    = "\x1b[38;2;255;214;236m";
let C_ROSE     = "\x1b[38;2;255;179;217m";
let C_LAVENDER = "\x1b[38;2;216;166;255m";
let C_MINT     = "\x1b[38;2;134;239;194m";
let C_PEACH    = "\x1b[38;2;255;184;140m";
let C_CORAL    = "\x1b[38;2;255;92;122m";
let C_MAUVE    = "\x1b[38;2;148;108;134m";
let C_GREY     = "\x1b[2m\x1b[38;2;120;108;116m";
let C_WHITE    = "\x1b[38;2;255;245;250m";
let C_BG_HEADER = "\x1b[48;2;38;16;31m";
let C_BG_SEL    = "\x1b[48;2;72;24;54m";
let C_BG_MODAL  = "\x1b[48;2;24;10;20m";
let C_BG_CODE   = "\x1b[48;2;32;15;27m";

fn col(app: AppState&, seq: const u8[:]) -> const u8[:] {
    return if app.no_color { "" } else { seq };
}

fn col2(app: AppState&, a: const u8[:], b: const u8[:], out: u8[>..]&) {
    if !app.no_color {
        out.append(a);
        out.append(b);
    }
}

struct AppState {
    session: Session&,
    eco: Ecosystem&,
    base_dir: u8[..512],
    provider_id: u8[..64],
    model: u8[..128],
    stream: bool = true,
    tools_enabled: bool = true,
    reasoning_enabled: bool = true,
    show_reasoning: bool = true,
    auto_approve: bool = false,
    no_color: bool = false,
    system_overridden: bool = false,
    attached_image: u8[..512]
}

enum ModalKind {
    None,
    Model,
    AddModel,
    Config,
    Context,
    Sessions,
    Help
}

struct LineVec {
    buf: u8[>..]&,
    spans: Span[>..]&
}

fn lv_push(lv: LineVec&, s: const u8[:]) {
    let sp = arena_put(lv.buf, s);
    lv.spans.push(sp);
}

fn lv_get(lv: LineVec&, idx: i64) -> const u8[:] {
    return arena_get(lv.buf, lv.spans[idx]);
}

struct TuiCtx {
    app: AppState&,
    raw_enabled: bool = false,
    rows: i32 = 24,
    cols: i32 = 80,

    input: u8[..4096],
    in_cur: i64 = 0,
    history: u8[..4096][64],
    hist_count: i64 = 0,
    hist_pos: i64 = 0,

    scroll_off: i64 = 0,
    auto_follow: bool = true,
    status_note: u8[..320],
    status_is_err: bool = false,

    is_streaming: bool = false,
    stream_content: u8[..32768],
    stream_reasoning: u8[..32768],
    stream_tool_note: u8[..256],

    modal: ModalKind = ModalKind.None,
    modal_filter: u8[..128],
    modal_prov_idx: i64 = -1,
    modal_sel: i64 = 0,
    modal_scroll: i64 = 0,
    ctx_raw_mode: bool = false,
    sess_list: SessionInfo[..128],

    wiz_field: i64 = 0,
    wiz_prov: u8[..64],
    wiz_id: u8[..128],
    wiz_alias: u8[..64],
    wiz_url: u8[..512],
    wiz_stream: bool = true,
    wiz_tools: bool = true,
    wiz_reasoning: bool = true,
    wiz_vision: bool = false
}

// UTF-8 helpers
fn utf8_next(s: const u8[:], pos: i64) -> i64, u32 {
    if pos >= s.len { return 0, 0; }
    let b0 = s[pos];
    if b0 < 0x80 { return 1, b0; }
    if (b0 & 0xE0) == 0xC0 && pos + 1 < s.len && (s[pos + 1] & 0xC0) == 0x80 {
        let cp = (((b0 & 0x1F) as u32) << 6) | (s[pos + 1] & 0x3F);
        return 2, cp;
    }
    if (b0 & 0xF0) == 0xE0 && pos + 2 < s.len &&
       (s[pos + 1] & 0xC0) == 0x80 && (s[pos + 2] & 0xC0) == 0x80 {
        let cp = (((b0 & 0x0F) as u32) << 12) | (((s[pos + 1] & 0x3F) as u32) << 6) |
                 (s[pos + 2] & 0x3F);
        return 3, cp;
    }
    if (b0 & 0xF8) == 0xF0 && pos + 3 < s.len &&
       (s[pos + 1] & 0xC0) == 0x80 && (s[pos + 2] & 0xC0) == 0x80 &&
       (s[pos + 3] & 0xC0) == 0x80 {
        let cp = (((b0 & 0x07) as u32) << 18) | (((s[pos + 1] & 0x3F) as u32) << 12) |
                 (((s[pos + 2] & 0x3F) as u32) << 6) | (s[pos + 3] & 0x3F);
        return 4, cp;
    }
    return 1, 63;
}

fn cp_width(cp: u32) -> i64 {
    if cp == 0 || cp < 0x20 || (cp >= 0x7F && cp < 0xA0) { return 0; }
    if (cp >= 0x0300 && cp <= 0x036F) || (cp >= 0xFE00 && cp <= 0xFE0F) { return 0; }
    if (cp >= 0x1100 && cp <= 0x115F) || (cp >= 0x2E80 && cp <= 0xA4CF) ||
       (cp >= 0xAC00 && cp <= 0xD7A3) || (cp >= 0xF900 && cp <= 0xFAFF) ||
       (cp >= 0xFE10 && cp <= 0xFE6F) || (cp >= 0xFF00 && cp <= 0xFF60) ||
       (cp >= 0x1F300 && cp <= 0x1FAFF) {
        return 2;
    }
    return 1;
}

fn str_display_width_plain(s: const u8[:]) -> i64 {
    var w: i64 = 0;
    var i: i64 = 0;
    while i < s.len {
        if s[i] == 0x1B && i + 1 < s.len && s[i + 1] == '[' {
            i += 2;
            while i < s.len && s[i] != 'm' { i += 1; }
            if i < s.len && s[i] == 'm' { i += 1; }
            continue;
        }
        let adv, cp = utf8_next(s, i);
        if adv == 0 { break; }
        w += cp_width(cp);
        i += adv;
    }
    return w;
}

fn append_clipped_plain(out: u8[>..]&, s: const u8[:], max_cols: i64) -> i64 {
    var w: i64 = 0;
    var i: i64 = 0;
    while i < s.len {
        let adv, cp = utf8_next(s, i);
        if adv == 0 { break; }
        if cp == '\n' || cp == '\r' || cp == '\t' {
            if w + 1 > max_cols { break; }
            out.push(' ');
            w += 1;
            i += adv;
            continue;
        }
        let cw = cp_width(cp);
        if w + cw > max_cols { break; }
        out.append(s[i .. i + adv]);
        w += cw;
        i += adv;
    }
    return w;
}

fn append_spaces(out: u8[>..]&, n: i64) {
    for i in n { out.push(' '); }
}

fn append_repeat(out: u8[>..]&, s: const u8[:], n: i64) {
    for i in n { out.append(s); }
}

fn push_wrapped_styled(lv: LineVec&, app: AppState&, prefix_ansi: const u8[:],
                       text_ansi: const u8[:], text: const u8[:], var max_width: i64,
                       markdown_mode: bool) {
    if max_width < 12 { max_width = 12; }
    var in_code_fence = false;

    if text.len == 0 {
        var b: u8[>..] = [];
        b.append(prefix_ansi);
        b.append(col(app, C_RESET));
        lv_push(lv, b);
        return;
    }

    var p: i64 = 0;
    while p < text.len {
        let rel = find(text[p..], "\n");
        let nl = if rel >= 0 { p + rel } else { text.len };
        var seg_end = nl;
        if seg_end > p && text[seg_end - 1] == '\r' { seg_end -= 1; }
        let line_raw = text[p .. seg_end];

        if markdown_mode && starts_with(line_raw, "```") {
            in_code_fence = !in_code_fence;
            var cb: u8[>..] = [];
            cb.append(prefix_ansi);
            cb.append(col(app, C_MAUVE));
            cb.append(if in_code_fence { "╭─ code: " } else { "╰───────" });
            if in_code_fence && line_raw.len > 3 {
                cb.append(col(app, C_SAKURA));
                cb.append(line_raw[3..]);
            }
            cb.append(col(app, C_RESET));
            lv_push(lv, cb);
            if rel < 0 { break; }
            p = nl + 1;
            continue;
        }

        var line_style: u8[>..] = [];
        if markdown_mode {
            if in_code_fence { col2(app, C_BG_CODE, C_ROSE, line_style); }
            else if line_raw.len > 0 && line_raw[0] == '#' { col2(app, C_BOLD, C_HOT_PINK, line_style); }
            else if starts_with(line_raw, "> ") { col2(app, C_ITALIC, C_LAVENDER, line_style); }
            else { line_style.append(text_ansi); }
        } else {
            line_style.append(text_ansi);
        }

        if line_raw.len == 0 {
            var b: u8[>..] = [];
            b.append(prefix_ansi);
            b.append(col(app, C_RESET));
            lv_push(lv, b);
        } else {
            var cur: i64 = 0;
            while cur < line_raw.len {
                var scan = cur;
                var last_space: i64 = -1;
                var w: i64 = 0;
                while scan < line_raw.len {
                    let adv, cp = utf8_next(line_raw, scan);
                    if adv == 0 { break; }
                    let cw = if cp == '\t' { 2 } else { cp_width(cp) };
                    if w + cw > max_width { break; }
                    if cp == ' ' { last_space = scan; }
                    w += cw;
                    scan += adv;
                }
                var cut = scan;
                var broke_at_space = false;
                if scan < line_raw.len && last_space > cur {
                    cut = last_space;
                    broke_at_space = true;
                } else if cut == cur {
                    let adv, _ = utf8_next(line_raw, cur);
                    cut += adv;
                }

                var out: u8[>..] = [];
                out.append(prefix_ansi);
                if in_code_fence {
                    out.append(col(app, C_MAUVE));
                    out.append("│ ");
                }
                out.append(line_style);

                var bold = false;
                var code = false;
                var q = cur;
                while q < cut {
                    if markdown_mode && !in_code_fence && q + 1 < cut &&
                       line_raw[q] == '*' && line_raw[q + 1] == '*' {
                        bold = !bold;
                        if bold { col2(app, C_BOLD, C_HOT_PINK, out); }
                        else {
                            out.append(col(app, C_RESET));
                            out.append(line_style);
                        }
                        q += 2;
                        continue;
                    }
                    if markdown_mode && !in_code_fence && line_raw[q] == '`' {
                        code = !code;
                        if code { col2(app, C_BG_CODE, C_ROSE, out); }
                        else {
                            out.append(col(app, C_RESET));
                            out.append(line_style);
                            if bold { col2(app, C_BOLD, C_HOT_PINK, out); }
                        }
                        q += 1;
                        continue;
                    }
                    if line_raw[q] == '\t' {
                        out.append("  ");
                        q += 1;
                    } else {
                        out.push(line_raw[q]);
                        q += 1;
                    }
                }
                out.append(col(app, C_RESET));
                lv_push(lv, out);

                cur = cut;
                if broke_at_space && cur < line_raw.len && line_raw[cur] == ' ' {
                    cur += 1;
                }
            }
        }
        if rel < 0 { break; }
        p = nl + 1;
    }
}

fn build_chat_lines(t: TuiCtx&, lv: LineVec&) {
    let app = t.app;
    let s = app.session;
    var wrap_w = t.cols as i64 - 6;
    if wrap_w < 20 { wrap_w = 20; }

    if s.msgs.len == 0 && !t.is_streaming {
        lv_push(lv, "");
        var b: u8[>..] = [];
        b.append("  ");
        col2(app, C_BOLD, C_HOT_PINK, b);
        b.append("✿ Welcome to nyaswarm");
        b.append(col(app, C_RESET));
        b.append(" ");
        format(b, col(app, C_ROSE), "(hot-reloadable JSON ecosystem · ",
               app.eco.providers.len, " providers · ", app.eco.models.len, " models)",
               col(app, C_RESET));
        lv_push(lv, b);

        b.clear();
        format(b, "  ", col(app, C_MAUVE), "Config:", col(app, C_RESET), " ",
               col(app, C_BLUSH), app.base_dir, "/{api.json,providers/*.json,models/*.json}",
               col(app, C_RESET));
        lv_push(lv, b);

        b.clear();
        format(b, "  ", col(app, C_MAUVE), "Context:", col(app, C_RESET), " ",
               col(app, C_BLUSH), s.jsonl_path, col(app, C_RESET));
        lv_push(lv, b);

        b.clear();
        format(b, "  ", col(app, C_MAUVE), "Tips:", col(app, C_RESET), " ",
               col(app, C_SAKURA), "/model", col(app, C_RESET), " switch/add/toggle · ",
               col(app, C_SAKURA), "/config", col(app, C_RESET), " inspect endpoints · ",
               col(app, C_SAKURA), "/reload", col(app, C_RESET), " hot-reload · ",
               col(app, C_SAKURA), "/help", col(app, C_RESET));
        lv_push(lv, b);
        lv_push(lv, "");
        return;
    }

    var prev_prov: u8[..64] = [];
    var prev_mod: u8[..128] = [];
    var hdr: u8[>..] = [];

    for m in s.msgs {
        hdr.clear();
        match m.role {
            User => {
                let tpart = if m.timestamp.len > 11 { m.timestamp[11..] } else { m.timestamp[..] };
                hdr.append("  ");
                col2(app, C_BOLD, C_SAKURA, hdr);
                format(hdr, "╭─ ✿ you", col(app, C_RESET), " ", col(app, C_MAUVE),
                       "#", m.id, " · ", tpart, col(app, C_RESET));
                lv_push(lv, hdr);

                if m.image_path.len > 0 {
                    hdr.clear();
                    let mime = if m.image_mime.len > 0 { m.image_mime[..] } else { "image" };
                    format(hdr, "  ", col(app, C_SAKURA), "│", col(app, C_RESET), " ",
                           col(app, C_PEACH), "📎 ", m.image_path, " (", mime, ")", col(app, C_RESET));
                    lv_push(lv, hdr);
                }
                let pref = str("  ", col(app, C_SAKURA), "│", col(app, C_RESET), " ");
                push_wrapped_styled(lv, app, pref, col(app, C_BLUSH),
                                    arena_get(s.arena, m.content), wrap_w, false);
                hdr.clear();
                format(hdr, "  ", col(app, C_SAKURA), "╰─", col(app, C_RESET));
                lv_push(lv, hdr);
            },
            Assistant => {
                let mp = if m.provider.len > 0 { m.provider[..] } else { s.active_provider[..] };
                let mm = if m.model.len > 0 { m.model[..] } else { s.active_model[..] };
                if prev_mod.len > 0 && (prev_prov != mp || prev_mod != mm) {
                    hdr.clear();
                    format(hdr, "  ", col(app, C_MAUVE), "── ✦ handoff to ", mp, " · ", mm,
                           " ──", col(app, C_RESET));
                    lv_push(lv, hdr);
                }
                set_cap_str(prev_prov, mp);
                set_cap_str(prev_mod, mm);

                hdr.clear();
                hdr.append("  ");
                col2(app, C_BOLD, C_BERRY, hdr);
                format(hdr, "◈ ", mp, col(app, C_RESET), " ",
                       col(app, C_HOT_PINK), "· ", mm, col(app, C_RESET), " ",
                       col(app, C_MAUVE), "#", m.id, col(app, C_RESET));
                lv_push(lv, hdr);

                let reas = arena_get(s.arena, m.reasoning);
                if app.show_reasoning && reas.len > 0 {
                    hdr.clear();
                    format(hdr, "    ", col(app, C_LAVENDER), "┊ 💭 reasoning", col(app, C_RESET));
                    lv_push(lv, hdr);
                    let rpref = str("    ", col(app, C_MAUVE), "┊", col(app, C_RESET), " ");
                    var rcol: u8[>..] = [];
                    col2(app, C_DIM, C_LAVENDER, rcol);
                    push_wrapped_styled(lv, app, rpref, rcol, reas, wrap_w - 2, false);
                }

                let content = arena_get(s.arena, m.content);
                if content.len > 0 {
                    push_wrapped_styled(lv, app, "    ", col(app, C_WHITE), content, wrap_w, true);
                }

                let tcs_raw = arena_get(s.arena, m.tool_calls_json);
                if tcs_raw.len > 0 {
                    var calls: ToolCall[>..] = [];
                    var tc_arena: u8[>..] = [];
                    if tools_parse_calls(tcs_raw, calls, tc_arena) {
                        for c in calls {
                            let cargs = arena_get(tc_arena, c.args);
                            hdr.clear();
                            format(hdr, "    ", col(app, C_PEACH), "⚙ call:", col(app, C_RESET), " ");
                            col2(app, C_BOLD, C_PEACH, hdr);
                            format(hdr, c.name, col(app, C_RESET), " ",
                                   col(app, C_MAUVE), cargs[..min(cargs.len, 80)], col(app, C_RESET));
                            lv_push(lv, hdr);
                        }
                    }
                }

                if m.prompt_tokens > 0 || m.completion_tokens > 0 || m.latency_ms > 0 {
                    hdr.clear();
                    format(hdr, "    ", col(app, C_MAUVE), "✦ ", m.prompt_tokens, "→",
                           m.completion_tokens, " tok · ", m.latency_ms, "ms", col(app, C_RESET));
                    lv_push(lv, hdr);
                }
            },
            Tool => {
                hdr.append("    ");
                format(hdr, col(app, C_MINT), "✓ tool:", col(app, C_RESET), " ");
                col2(app, C_BOLD, C_MINT, hdr);
                format(hdr, if m.tool_name.len > 0 { m.tool_name[..] } else { "tool" },
                       col(app, C_RESET));
                lv_push(lv, hdr);

                let content = arena_get(s.arena, m.content);
                var preview: u8[>..] = [];
                let clip_len = min(content.len, 1150);
                var nl_seen: i64 = 0;
                for idx in clip_len {
                    let ch = content[idx];
                    if ch == '\n' {
                        nl_seen += 1;
                        if nl_seen >= 10 {
                            preview.append("\n... (full output in /context)");
                            break;
                        }
                    }
                    preview.push(ch);
                }
                let tpref = str("    ", col(app, C_MAUVE), "│", col(app, C_RESET), " ");
                push_wrapped_styled(lv, app, tpref, col(app, C_MINT), preview, wrap_w - 2, false);
            },
            System => {},
        }
        lv_push(lv, "");
    }

    if t.is_streaming {
        hdr.clear();
        hdr.append("  ");
        col2(app, C_BOLD, C_BERRY, hdr);
        format(hdr, "◈ ", app.provider_id, col(app, C_RESET), " ",
               col(app, C_HOT_PINK), "· ", app.model, col(app, C_RESET), " ",
               col(app, C_SAKURA), "(streaming...)", col(app, C_RESET));
        lv_push(lv, hdr);

        if app.show_reasoning && t.stream_reasoning.len > 0 {
            hdr.clear();
            format(hdr, "    ", col(app, C_LAVENDER), "┊ 💭 reasoning", col(app, C_RESET));
            lv_push(lv, hdr);
            let rpref = str("    ", col(app, C_MAUVE), "┊", col(app, C_RESET), " ");
            var rcol: u8[>..] = [];
            col2(app, C_DIM, C_LAVENDER, rcol);
            push_wrapped_styled(lv, app, rpref, rcol, t.stream_reasoning, wrap_w - 2, false);
        }
        if t.stream_content.len > 0 {
            push_wrapped_styled(lv, app, "    ", col(app, C_WHITE), t.stream_content, wrap_w, true);
        } else if t.stream_tool_note.len > 0 {
            hdr.clear();
            format(hdr, "    ", col(app, C_PEACH), "⚙ ", t.stream_tool_note, col(app, C_RESET));
            lv_push(lv, hdr);
        } else {
            hdr.clear();
            format(hdr, "    ", col(app, C_SAKURA), "✿ thinking...", col(app, C_RESET));
            lv_push(lv, hdr);
        }
    }
}

fn collect_filtered_models(t: TuiCtx&, idxs: i64[>..]&) {
    idxs.clear();
    let eco = t.app.eco;
    let prov_filter = if t.modal_prov_idx >= 0 && t.modal_prov_idx < eco.providers.len {
        eco.providers[t.modal_prov_idx].id[..]
    } else {
        ""
    };
    for m, i in eco.models {
        if prov_filter.len > 0 && strcasecmp_ascii(m.provider_id, prov_filter) != 0 { continue; }
        if t.modal_filter.len > 0 {
            if strcasestr_ascii(m.id, t.modal_filter) < 0 &&
               strcasestr_ascii(m.name, t.modal_filter) < 0 &&
               strcasestr_ascii(m.alias, t.modal_filter) < 0 &&
               strcasestr_ascii(m.provider_id, t.modal_filter) < 0 {
                continue;
            }
        }
        idxs.push(i);
    }
}

fn draw_box_line(f: u8[>..]&, app: AppState&, row: i64, c_col: i64, width: i64,
                 bg: const u8[:], border_col: const u8[:], left: const u8[:],
                 content_ansi: const u8[:], plain_text: const u8[:], right: const u8[:]) {
    format(f, "\x1b[", row, ";", c_col, "H", bg, border_col, left, content_ansi);
    let inner = width - 2;
    let used = append_clipped_plain(f, plain_text, inner);
    append_spaces(f, inner - used);
    format(f, border_col, right, col(app, C_RESET));
}

fn init_wizard(t: TuiCtx&) {
    t.modal = ModalKind.AddModel;
    t.wiz_field = 1;
    set_cap_str(t.wiz_prov, t.app.provider_id);
    t.wiz_id.clear();
    t.wiz_alias.clear();
    t.wiz_url.clear();
    let p = ecosystem_find_provider(t.app.eco, t.wiz_prov);
    t.wiz_stream = if p { p.default_stream } else { true };
    t.wiz_tools = if p { p.default_tools } else { true };
    t.wiz_reasoning = if p { p.default_reasoning } else { true };
    t.wiz_vision = false;
}

fn format_right_pad(out: u8[>..]&, s: const u8[:], width: i64) {
    out.append(s);
    if s.len < width { append_spaces(out, width - s.len); }
}

fn render_modal(t: TuiCtx&, f: u8[>..]&) {
    let app = t.app;
    let cols = t.cols as i64;
    let rows = t.rows as i64;
    var mw = cols - 6;
    if mw > 100 { mw = 100; }
    if mw < 44 { mw = cols - 2; }
    var mh = rows - 6;
    if mh > 26 { mh = 26; }
    if mh < 13 { mh = rows - 2; }
    let mcol = (cols - mw) / 2 + 1;
    let mrow = (rows - mh) / 2 + 1;
    let bg = col(app, C_BG_MODAL);
    let bd = col(app, C_HOT_PINK);

    format(f, "\x1b[", mrow, ";", mcol, "H", bg, bd, "╭");
    append_repeat(f, "─", mw - 2);
    format(f, "╮", col(app, C_RESET));

    var hdr_col: u8[>..] = [];
    col2(app, C_BOLD, C_HOT_PINK, hdr_col);
    var sel_fg: u8[>..] = [];
    col2(app, C_BOLD, C_WHITE, sel_fg);

    match t.modal {
        Model => {
            let pf = if t.modal_prov_idx >= 0 && t.modal_prov_idx < app.eco.providers.len {
                app.eco.providers[t.modal_prov_idx].id[..]
            } else {
                "all"
            };
            let title = str(" ✿ Models (", app.eco.models.len, ")  [Tab provider: ", pf,
                            "]  [Ctrl+A add model]");
            draw_box_line(f, app, mrow + 1, mcol, mw, bg, bd, "│", hdr_col, title, "│");
            let fbar = str(" filter: ", t.modal_filter, "_");
            draw_box_line(f, app, mrow + 2, mcol, mw, bg, bd, "│", col(app, C_BLUSH), fbar, "│");

            var idxs: i64[>..] = [];
            collect_filtered_models(t, idxs);
            if t.modal_sel >= idxs.len { t.modal_sel = if idxs.len > 0 { idxs.len - 1 } else { 0 }; }
            if t.modal_sel < 0 { t.modal_sel = 0; }

            let list_h = mh - 5;
            if t.modal_sel < t.modal_scroll { t.modal_scroll = t.modal_sel; }
            if t.modal_sel >= t.modal_scroll + list_h { t.modal_scroll = t.modal_sel - list_h + 1; }

            for r in list_h {
                let idx_pos = t.modal_scroll + r;
                if idx_pos < idxs.len {
                    let m = app.eco.models[idxs[idx_pos]];
                    let is_sel = idx_pos == t.modal_sel;
                    let has_auth = ecosystem_provider_has_auth(app.eco, m.provider_id);
                    let is_cur = strcasecmp_ascii(m.provider_id, app.provider_id) == 0 &&
                                 m.id == app.model;
                    var line: u8[>..] = [];
                    line.push(' ');
                    line.append(if is_cur { "●" } else if has_auth { " " } else { "×" });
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
                        if m.alias.len > 0 { line.append(m.alias); }
                        if m.chat_url.len > 0 { line.append(" ✦url"); }
                    } else {
                        line.append("[no token]");
                    }
                    let fg = if !has_auth {
                        col(app, C_GREY)
                    } else if is_sel {
                        sel_fg[..]
                    } else {
                        col(app, C_ROSE)
                    };
                    draw_box_line(f, app, mrow + 3 + r, mcol, mw,
                                  if is_sel { col(app, C_BG_SEL) } else { bg }, bd, "│", fg, line, "│");
                } else {
                    let empty_msg = if idxs.len == 0 && r == 0 {
                        " (no models — press Ctrl+A to add one)"
                    } else {
                        ""
                    };
                    draw_box_line(f, app, mrow + 3 + r, mcol, mw, bg, bd, "│",
                                  col(app, C_MAUVE), empty_msg, "│");
                }
            }
            draw_box_line(f, app, mrow + mh - 2, mcol, mw, bg, bd, "│", col(app, C_MAUVE),
                          " Enter select · Ctrl+A add · Ctrl+S stream · Ctrl+T tools · Ctrl+R live fetch",
                          "│");
        },
        AddModel => {
            draw_box_line(f, app, mrow + 1, mcol, mw, bg, bd, "│", hdr_col,
                          " ✿ Add Model to .nyaswarm/models/<provider>.json", "│");
            let labels = [
                "Provider ID", "Model ID", "Alias (opt)", "Endpoint URL override (opt)",
                "Stream (Space toggle)", "Tools (Space toggle)", "Reasoning (Space toggle)",
                "Vision (Space toggle)", "Save to JSON & Activate"
            ];
            let list_h = mh - 4;
            for r in list_h {
                if r < 9 {
                    let sel = t.wiz_field == r;
                    var line: u8[>..] = [];
                    if r < 8 {
                        line.append("   ");
                        format_right_pad(line, labels[r], 28);
                        line.append(" : ");
                    }
                    if r == 0 { format(line, t.wiz_prov, if sel { "_" } else { "" }); }
                    else if r == 1 { format(line, t.wiz_id, if sel { "_" } else { "" }); }
                    else if r == 2 { format(line, t.wiz_alias, if sel { "_" } else { "" }); }
                    else if r == 3 { format(line, t.wiz_url, if sel { "_" } else { "" }); }
                    else if r == 4 { format(line, "[", if t.wiz_stream { "true" } else { "false" }, "]"); }
                    else if r == 5 { format(line, "[", if t.wiz_tools { "true" } else { "false" }, "]"); }
                    else if r == 6 { format(line, "[", if t.wiz_reasoning { "true" } else { "false" }, "]"); }
                    else if r == 7 { format(line, "[", if t.wiz_vision { "true" } else { "false" }, "]"); }
                    else {
                        let pn = if t.wiz_prov.len > 0 { t.wiz_prov[..] } else { "custom" };
                        format(line, "   >> [ Save to ", app.base_dir, "/models/", pn, ".json ] <<");
                    }
                    let fg = if sel { sel_fg[..] } else if r == 8 { col(app, C_MINT) } else { col(app, C_ROSE) };
                    draw_box_line(f, app, mrow + 2 + r, mcol, mw,
                                  if sel { col(app, C_BG_SEL) } else { bg }, bd, "│", fg, line, "│");
                } else {
                    draw_box_line(f, app, mrow + 2 + r, mcol, mw, bg, bd, "│", col(app, C_MAUVE), "", "│");
                }
            }
            draw_box_line(f, app, mrow + mh - 2, mcol, mw, bg, bd, "│", col(app, C_MAUVE),
                          " ↑↓/Tab field · Space toggle bool · Enter save · Esc cancel", "│");
        },
        Config => {
            let title = str(" ◈ Ecosystem Config (", app.base_dir, ") [Hot-Reload Enabled]");
            draw_box_line(f, app, mrow + 1, mcol, mw, bg, bd, "│", hdr_col, title, "│");

            var cbuf: u8[>..] = [];
            var cspans: Span[>..] = [];
            var clv = LineVec { buf: cbuf, spans: cspans };
            lv_push(clv, str(" Manual (ASD-STE100): ", app.base_dir, "/MANUAL.md"));
            lv_push(clv, str(" Instructions: ", app.eco.instructions_path,
                             " (", app.eco.default_instructions.len, " chars)"));
            lv_push(clv, " Providers (providers/*.json + api.json):");
            var kbuf: u8[>..] = [];
            var hbuf: u8[>..] = [];
            var pfbuf: u8[>..] = [];
            for &p in app.eco.providers {
                let has_k = ecosystem_resolve_api_key(app.eco, p.id, kbuf, hbuf, pfbuf);
                var lb: u8[>..] = [];
                lb.append("   ");
                format_right_pad(lb, p.id, 11);
                lb.append(" key=");
                format_right_pad(lb, if has_k { "SET" } else { "MISSING" }, 7);
                lb.append(" mode=");
                format_right_pad(lb, p.reasoning_mode, 17);
                format(lb, " ", p.chat_url);
                lv_push(clv, lb);
            }
            lv_push(clv, " Models (models/*.json — [S]tream [T]ools [R]eason [V]ision):");
            for &m in app.eco.models {
                var lb: u8[>..] = [];
                lb.append("   ");
                format_right_pad(lb, m.provider_id, 11);
                lb.push(' ');
                format_right_pad(lb, m.id, 34);
                format(lb, " [",
                       if m.stream { "S" } else { "-" },
                       if m.tools { "T" } else { "-" },
                       if m.reasoning { "R" } else { "-" },
                       if m.vision { "V" } else { "-" }, "] ",
                       if m.chat_url.len > 0 { m.chat_url[..] } else { m.source_file[..] });
                lv_push(clv, lb);
            }

            let list_h = mh - 4;
            if t.modal_scroll > clv.spans.len - list_h { t.modal_scroll = clv.spans.len - list_h; }
            if t.modal_scroll < 0 { t.modal_scroll = 0; }
            for r in list_h {
                let idx = t.modal_scroll + r;
                let txt = if idx < clv.spans.len { lv_get(clv, idx) } else { "" };
                draw_box_line(f, app, mrow + 2 + r, mcol, mw, bg, bd, "│", col(app, C_ROSE), txt, "│");
            }
            draw_box_line(f, app, mrow + mh - 2, mcol, mw, bg, bd, "│", col(app, C_MAUVE),
                          " ↑↓ scroll · r hot-reload from disk · Esc close", "│");
        },
        Context => {
            let title = str(" ◈ Transparent Context [",
                            if t.ctx_raw_mode { "Raw JSONL" } else { "Summary" },
                            "] (", app.session.jsonl_path, ")");
            draw_box_line(f, app, mrow + 1, mcol, mw, bg, bd, "│", hdr_col, title, "│");
            let meta = str(" session=", app.session.session_id, " · msgs=", app.session.msgs.len,
                           " · size=", app.session.file_bytes, " B · active=",
                           app.session.active_provider, ":", app.session.active_model);
            draw_box_line(f, app, mrow + 2, mcol, mw, bg, bd, "│", col(app, C_BLUSH), meta, "│");

            var cbuf: u8[>..] = [];
            var cspans: Span[>..] = [];
            var clv = LineVec { buf: cbuf, spans: cspans };
            if t.ctx_raw_mode {
                var raw: u8[>..] = [];
                if read_file(app.session.jsonl_path, raw) {
                    var lno: i64 = 1;
                    each_split(raw, '\n') { line =>
                        if line.len > 0 {
                            var lb: u8[>..] = [];
                            lb.push(' ');
                            format_int(lb, lno, 10, 2, ' ');
                            format(lb, ": ", line);
                            lno += 1;
                            lv_push(clv, lb);
                        }
                    };
                }
            } else {
                for m in app.session.msgs {
                    let c = arena_get(app.session.arena, m.content);
                    var lb: u8[>..] = [];
                    format(lb, " #", m.id, " [", role_str(m.role), "] (",
                           if m.provider.len > 0 { m.provider[..] } else { "-" }, "/",
                           if m.model.len > 0 { m.model[..] } else { "-" }, ") ");
                    let take = min(c.len, 55);
                    for k in take {
                        let ch = c[k];
                        lb.push(if ch == '\n' || ch == '\r' { ' ' } else { ch });
                    }
                    lv_push(clv, lb);
                }
                if clv.spans.len == 0 {
                    lv_push(clv, " (empty session — send a message to populate JSONL)");
                }
            }

            let list_h = mh - 5;
            if t.modal_scroll > clv.spans.len - list_h { t.modal_scroll = clv.spans.len - list_h; }
            if t.modal_scroll < 0 { t.modal_scroll = 0; }
            for r in list_h {
                let idx = t.modal_scroll + r;
                let txt = if idx < clv.spans.len { lv_get(clv, idx) } else { "" };
                draw_box_line(f, app, mrow + 3 + r, mcol, mw, bg, bd, "│", col(app, C_ROSE), txt, "│");
            }
            draw_box_line(f, app, mrow + mh - 2, mcol, mw, bg, bd, "│", col(app, C_MAUVE),
                          " ↑↓/PgUp/PgDn scroll · v toggle Raw JSONL/Summary · m export .md · Esc close",
                          "│");
        },
        Sessions => {
            draw_box_line(f, app, mrow + 1, mcol, mw, bg, bd, "│", hdr_col,
                          " ✿ Saved Sessions (.nyaswarm/sessions/*.jsonl)", "│");
            let list_h = mh - 4;
            if t.modal_sel >= t.sess_list.len {
                t.modal_sel = if t.sess_list.len > 0 { t.sess_list.len - 1 } else { 0 };
            }
            if t.modal_sel < 0 { t.modal_sel = 0; }
            if t.modal_sel < t.modal_scroll { t.modal_scroll = t.modal_sel; }
            if t.modal_sel >= t.modal_scroll + list_h { t.modal_scroll = t.modal_sel - list_h + 1; }

            for r in list_h {
                let idx = t.modal_scroll + r;
                if idx < t.sess_list.len {
                    let si = t.sess_list[idx];
                    let is_sel = idx == t.modal_sel;
                    let is_cur = si.session_id == app.session.session_id;
                    var line: u8[>..] = [];
                    line.push(' ');
                    line.append(if is_cur { "●" } else { " " });
                    line.push(' ');
                    format_right_pad(line, si.session_id, 17);
                    line.push(' ');
                    format_int(line, si.msg_count, 10, 2, ' ');
                    line.append(" msgs ");
                    format_int(line, si.file_bytes, 10, 5, ' ');
                    line.append("B  ");
                    format_right_pad(line, si.last_provider, 10);
                    format(line, " ", si.preview[..min(si.preview.len, 26)]);
                    draw_box_line(f, app, mrow + 2 + r, mcol, mw,
                                  if is_sel { col(app, C_BG_SEL) } else { bg }, bd, "│",
                                  if is_sel { sel_fg[..] } else { col(app, C_ROSE) }, line, "│");
                } else {
                    let empty_msg = if t.sess_list.len == 0 && r == 0 { " (no saved sessions)" } else { "" };
                    draw_box_line(f, app, mrow + 2 + r, mcol, mw, bg, bd, "│",
                                  col(app, C_MAUVE), empty_msg, "│");
                }
            }
            draw_box_line(f, app, mrow + mh - 2, mcol, mw, bg, bd, "│", col(app, C_MAUVE),
                          " ↑↓ select · Enter resume session · n new session · Esc close", "│");
        },
        Help => {
            let help_lines = [
                " Ecosystem & Customization (.nyaswarm/):",
                "   /model [id|alias]   Model picker (Ctrl+O) · Ctrl+A add · Ctrl+S stream · Ctrl+T tools",
                "   /add-model          Open guided Add Model wizard (writes .nyaswarm/models/<p>.json)",
                "   /add-provider <id> <chat_url> [env=VAR]  Add a custom provider JSON",
                "   /set-key <prov> <key|$ENV>               Update .nyaswarm/api.json",
                "   /config             Inspect loaded providers, models, endpoints, and API key status",
                "   /reload             Hot-reload api.json, providers/*.json, models/*.json (auto on edit)",
                "   /provider <id>      Switch provider to any configured provider in providers/*.json",
                "   /context [raw]      Inspect transparent JSONL context | /sessions  Resume session",
                "   /new | /fork | /rewind <n> | /export md | /attach <img> | /swarm <prompt>",
                "   /stream | /tools | /reasoning | /auto   Toggle runtime features",
                " Keys: PgUp/PgDn scroll · Tab autocomplete · Ctrl+O picker · Esc stop/close"
            ];
            draw_box_line(f, app, mrow + 1, mcol, mw, bg, bd, "│", hdr_col,
                          " ✿ nyaswarm Help & Keybindings", "│");
            let list_h = mh - 4;
            for r in list_h {
                let txt = if r < help_lines.len { help_lines[r] } else { "" };
                draw_box_line(f, app, mrow + 2 + r, mcol, mw, bg, bd, "│",
                              col(app, C_BLUSH), txt, "│");
            }
            draw_box_line(f, app, mrow + mh - 2, mcol, mw, bg, bd, "│", col(app, C_MAUVE),
                          " Press Esc or Enter to close", "│");
        },
        None => {},
    }

    format(f, "\x1b[", mrow + mh - 1, ";", mcol, "H", bg, bd, "╰");
    append_repeat(f, "─", mw - 2);
    format(f, "╯", col(app, C_RESET));
}

fn render_frame(t: TuiCtx&) {
    let app = t.app;
    posix_winsize(t.rows, t.cols);
    let rows = t.rows as i64;
    let cols = t.cols as i64;
    var f: u8[>..] = [];
    f.append("\x1b[?2026h\x1b[H");

    let mc = ecosystem_find_model(app.eco, app.model, app.provider_id);
    let eff_stream = app.stream && (if mc { mc.stream } else { true });
    let eff_tools = app.tools_enabled && (if mc { mc.tools } else { true });
    let eff_reas = app.reasoning_enabled && (if mc { mc.reasoning } else { true });

    let h1 = str(" (=^･ω･^=) nyaswarm   [", app.provider_id, "] ", app.model);
    var h2: u8[>..] = [];
    format(h2, " ctx: ", app.session.jsonl_path, " (", app.session.msgs.len, " msgs · ");
    format_flt(h2, app.session.file_bytes / 1024.0, 1);
    h2.append(" KB) ");
    let h3 = str(" stream:", if eff_stream { "on" } else { "off" },
                 " tools:", if eff_tools { "on" } else { "off" },
                 " reason:", if eff_reas { "on" } else { "off" });

    var hdr_bold_pink: u8[>..] = [];
    col2(app, C_BOLD, C_HOT_PINK, hdr_bold_pink);
    draw_box_line(f, app, 1, 1, cols, col(app, C_BG_HEADER), col(app, C_HOT_PINK),
                  "╭", hdr_bold_pink, h1, "╮");
    draw_box_line(f, app, 2, 1, cols, col(app, C_BG_HEADER), col(app, C_HOT_PINK),
                  "│", col(app, C_BLUSH), h2, "│");
    draw_box_line(f, app, 3, 1, cols, col(app, C_BG_HEADER), col(app, C_HOT_PINK),
                  "╰", col(app, C_MAUVE), h3, "╯");

    let vp_top: i64 = 4;
    var vp_rows = rows - 7;
    if vp_rows < 2 { vp_rows = 2; }

    var lbuf: u8[>..] = [];
    var lspans: Span[>..] = [];
    var lv = LineVec { buf: lbuf, spans: lspans };
    build_chat_lines(t, lv);

    let total = lv.spans.len;
    let max_scroll = if total > vp_rows { total - vp_rows } else { 0 };
    if t.auto_follow { t.scroll_off = 0; }
    if t.scroll_off > max_scroll { t.scroll_off = max_scroll; }
    if t.scroll_off < 0 { t.scroll_off = 0; }
    let start_line = max_scroll - t.scroll_off;

    for r in vp_rows {
        format(f, "\x1b[", vp_top + r, ";1H\x1b[2K");
        let idx = start_line + r;
        if idx >= 0 && idx < total {
            f.append(lv_get(lv, idx));
        }
        if max_scroll > 0 {
            let thumb = (start_line * (vp_rows - 1)) / max_scroll;
            format(f, "\x1b[", vp_top + r, ";", cols, "H",
                   if r == thumb { col(app, C_HOT_PINK) } else { col(app, C_MAUVE) },
                   if r == thumb { "┃" } else { "┆" }, col(app, C_RESET));
        }
    }

    let status_row = rows - 3;
    format(f, "\x1b[", status_row, ";1H\x1b[2K");
    if t.is_streaming {
        format(f, " ", col(app, C_BERRY), "✦ streaming from ", app.provider_id,
               " (", app.model, ")... press Esc to stop", col(app, C_RESET));
    } else if t.status_note.len > 0 {
        format(f, " ", if t.status_is_err { col(app, C_CORAL) } else { col(app, C_MINT) },
               t.status_note, col(app, C_RESET));
    } else if app.attached_image.len > 0 {
        format(f, " ", col(app, C_PEACH), "📎 image attached for next turn: ",
               app.attached_image, " (/detach to clear)", col(app, C_RESET));
    } else if t.scroll_off > 0 {
        format(f, " ", col(app, C_SAKURA), "↑ scrolled +", t.scroll_off,
               " lines (PgDn to jump to bottom)", col(app, C_RESET));
    } else {
        format(f, " ", col(app, C_MAUVE), "✿ ready · hot-reload active on ",
               app.base_dir, " · Ctrl+O model picker", col(app, C_RESET));
    }

    let in_top = rows - 2;
    format(f, "\x1b[", in_top, ";1H", col(app, C_HOT_PINK), "╭");
    append_repeat(f, "─", cols - 2);
    format(f, "╮", col(app, C_RESET));

    let prompt = " nya ❯ ";
    let prompt_w: i64 = 7;
    var box_inner_w = cols - 2 - prompt_w;
    if box_inner_w < 8 { box_inner_w = 8; }

    var view_start: i64 = 0;
    if t.in_cur >= box_inner_w {
        view_start = t.in_cur - box_inner_w + 1;
        while view_start < t.in_cur && (t.input[view_start] & 0xC0) == 0x80 {
            view_start += 1;
        }
    }

    format(f, "\x1b[", in_top + 1, ";1H", col(app, C_HOT_PINK), "│");
    col2(app, C_BOLD, C_BERRY, f);
    format(f, prompt, col(app, C_WHITE));
    let drawn = append_clipped_plain(f, t.input[view_start..], box_inner_w);
    append_spaces(f, box_inner_w - drawn);
    format(f, col(app, C_HOT_PINK), "│", col(app, C_RESET));

    format(f, "\x1b[", in_top + 2, ";1H", col(app, C_HOT_PINK), "╰");
    append_repeat(f, "─", cols - 2);
    format(f, "╯", col(app, C_RESET));

    let is_modal = match t.modal { None => false, _ => true };
    if is_modal {
        render_modal(t, f);
    }

    if !is_modal && !t.is_streaming {
        let clen = if t.in_cur > view_start { t.in_cur - view_start } else { 0 };
        var cur_x = 1 + 1 + prompt_w + str_display_width_plain(t.input[view_start .. view_start + clen]);
        if cur_x > cols - 1 { cur_x = cols - 1; }
        format(f, "\x1b[", in_top + 1, ";", cur_x, "H\x1b[?25h");
    } else {
        f.append("\x1b[?25l");
    }

    f.append("\x1b[?2026l");
    posix_write_stdout_raw(f);
}

let KEY_NONE: i32 = 0;
let KEY_ESC: i32 = 27;
let KEY_ENTER: i32 = 1000;
let KEY_BACKSPACE: i32 = 1001;
let KEY_TAB: i32 = 1002;
let KEY_UP: i32 = 1003;
let KEY_DOWN: i32 = 1004;
let KEY_LEFT: i32 = 1005;
let KEY_RIGHT: i32 = 1006;
let KEY_HOME: i32 = 1007;
let KEY_END: i32 = 1008;
let KEY_DEL: i32 = 1009;
let KEY_PGUP: i32 = 1010;
let KEY_PGDN: i32 = 1011;
let KEY_MOUSE_UP: i32 = 1012;
let KEY_MOUSE_DOWN: i32 = 1013;

fn read_key_timeout(timeout_ms: i32) -> i32 {
    let c = posix_read_stdin_byte_timeout(timeout_ms);
    if c < 0 { return KEY_NONE; }
    if c == 13 || c == 10 { return KEY_ENTER; }
    if c == 127 || c == 8 { return KEY_BACKSPACE; }
    if c == 9 { return KEY_TAB; }
    if c == 27 {
        let s0 = posix_read_stdin_byte_timeout(20);
        if s0 < 0 { return KEY_ESC; }
        if s0 == '[' {
            let s1 = posix_read_stdin_byte_timeout(20);
            if s1 < 0 { return KEY_ESC; }
            if s1 == 'M' {
                let m0 = posix_read_stdin_byte_timeout(20);
                let m1 = posix_read_stdin_byte_timeout(20);
                let m2 = posix_read_stdin_byte_timeout(20);
                if m0 < 0 || m1 < 0 || m2 < 0 { return KEY_NONE; }
                let btn = (m0 - 32) & 0x43;
                if btn == 64 { return KEY_MOUSE_UP; }
                if btn == 65 { return KEY_MOUSE_DOWN; }
                return KEY_NONE;
            }
            if (s1 >= '0' && s1 <= '9') || s1 == '<' || s1 == '?' {
                var csi: u8[..32] = [];
                csi.push(s1 as! u8);
                while csi.len + 1 < 32 {
                    let ch = posix_read_stdin_byte_timeout(20);
                    if ch < 0 { break; }
                    csi.push(ch as! u8);
                    if ch >= 0x40 && ch <= 0x7E { break; }
                }
                let last = csi[csi.len - 1];
                if csi[0] == '<' && (last == 'M' || last == 'm') {
                    let semi = find(csi[1..], ";");
                    let num_slice = if semi >= 0 { csi[1 .. 1 + semi] } else { csi[1 .. csi.len - 1] };
                    let btn, ok = parse_int(num_slice);
                    if ok && btn == 64 { return KEY_MOUSE_UP; }
                    if ok && btn == 65 { return KEY_MOUSE_DOWN; }
                    return KEY_NONE;
                }
                if last == '~' {
                    if csi[0] == '1' || csi[0] == '7' { return KEY_HOME; }
                    if csi[0] == '3' { return KEY_DEL; }
                    if csi[0] == '4' || csi[0] == '8' { return KEY_END; }
                    if csi[0] == '5' { return KEY_PGUP; }
                    if csi[0] == '6' { return KEY_PGDN; }
                }
                return KEY_NONE;
            } else {
                if s1 == 'A' { return KEY_UP; }
                if s1 == 'B' { return KEY_DOWN; }
                if s1 == 'C' { return KEY_RIGHT; }
                if s1 == 'D' { return KEY_LEFT; }
                if s1 == 'H' { return KEY_HOME; }
                if s1 == 'F' { return KEY_END; }
                return KEY_NONE;
            }
        } else if s0 == 'O' {
            let s1 = posix_read_stdin_byte_timeout(20);
            if s1 < 0 { return KEY_ESC; }
            if s1 == 'H' { return KEY_HOME; }
            if s1 == 'F' { return KEY_END; }
        }
        return KEY_ESC;
    }
    return c;
}

fn tui_confirm_tool_modal(t: TuiCtx&, tool_name: const u8[:], summary: const u8[:]) -> bool {
    let app = t.app;
    posix_winsize(t.rows, t.cols);
    let cols = t.cols as i64;
    let rows = t.rows as i64;
    var f: u8[>..] = [];
    var mw = cols - 8;
    if mw > 76 { mw = 76; }
    if mw < 36 { mw = cols - 2; }
    let mcol = (cols - mw) / 2 + 1;
    var mrow = rows / 2 - 2;
    if mrow < 4 { mrow = 4; }
    let bg = col(app, C_BG_MODAL);
    let bd = col(app, C_PEACH);

    format(f, "\x1b[", mrow, ";", mcol, "H", bg, bd, "╭");
    append_repeat(f, "─", mw - 2);
    format(f, "╮", col(app, C_RESET));

    let h = str(" ⚙ Tool Approval Required: ", tool_name);
    var pcol: u8[>..] = [];
    col2(app, C_BOLD, C_PEACH, pcol);
    draw_box_line(f, app, mrow + 1, mcol, mw, bg, bd, "│", pcol, h, "│");
    draw_box_line(f, app, mrow + 2, mcol, mw, bg, bd, "│", col(app, C_BLUSH), summary, "│");
    draw_box_line(f, app, mrow + 3, mcol, mw, bg, bd, "│", col(app, C_MINT),
                  " [y] Allow once   [a] Auto-approve session   [n/Esc] Deny", "│");
    format(f, "\x1b[", mrow + 4, ";", mcol, "H", bg, bd, "╰");
    append_repeat(f, "─", mw - 2);
    format(f, "╯", col(app, C_RESET));
    posix_write_stdout_raw(f);

    loop {
        let k = read_key_timeout(100);
        if k == 'y' || k == 'Y' { return true; }
        if k == 'a' || k == 'A' {
            t.app.auto_approve = true;
            return true;
        }
        if k == 'n' || k == 'N' || k == KEY_ESC || k == 3 { return false; }
    }
}

fn set_status(t: TuiCtx&, is_err: bool, msg: const u8[:]) {
    set_cap_str(t.status_note, msg);
    t.status_is_err = is_err;
}

fn check_hot_reload(t: TuiCtx&, notify: bool) {
    if ecosystem_reload_if_changed(t.app.eco) {
        if !t.app.system_overridden {
            session_set_system_prompt(t.app.session, t.app.eco.default_instructions);
        }
        if notify {
            set_status(t, false, str("✦ Hot-reloaded .nyaswarm config (",
                                     t.app.eco.providers.len, " providers, ",
                                     t.app.eco.models.len, " models)"));
        }
    }
}

fn open_sessions_modal(t: TuiCtx&) {
    t.sess_list.clear();
    var bd: u8[..512] = [];
    set_cap_str(bd, t.app.base_dir);
    let list = session_list(bd);
    for si in list {
        if t.sess_list.len < t.sess_list.cap { t.sess_list.push(si); }
    }
    t.modal = ModalKind.Sessions;
    t.modal_sel = 0;
    t.modal_scroll = 0;
}

fn switch_to_model(t: TuiCtx&, prov_id: const u8[:], model_id: const u8[:]) {
    set_cap_str(t.app.provider_id, prov_id);
    set_cap_str(t.app.model, model_id);
    session_record_switch(t.app.session, t.app.provider_id, t.app.model);
    set_status(t, false, str("Switched to [", t.app.provider_id, "] ", t.app.model,
                             " (recorded in ", t.app.session.jsonl_path, ")"));
}

fn first_model_for_provider(eco: Ecosystem&, prov_id: const u8[:]) -> const u8[:] {
    for &m in eco.models {
        if strcasecmp_ascii(m.provider_id, prov_id) == 0 { return m.id; }
    }
    return "";
}

fn append_capped<A>(dst: A&, src: const u8[:]) {
    let rem = dst.cap - dst.len;
    let take = min(src.len, rem);
    if take > 0 { dst.append(src[..take]); }
}

fn run_swarm_query(t: TuiCtx&, prompt: const u8[:]) {
    check_hot_reload(t, false);
    session_add_msg(t.app.session, Role.User, "user", "local", prompt);

    var orig_prov: u8[..64] = [];
    var orig_mod: u8[..128] = [];
    set_cap_str(orig_prov, t.app.provider_id);
    set_cap_str(orig_mod, t.app.model);

    fn on_delta(kind: DeltaKind, text: const u8[:]) {
        match kind {
            Content => append_capped(t.stream_content, text),
            Reasoning => append_capped(t.stream_reasoning, text),
            Status => {},
        }
        t.auto_follow = true;
        render_frame(t);
    }
    fn on_cancel() -> bool {
        if posix_poll_sigwinch() != 0 { render_frame(t); }
        let k = read_key_timeout(0);
        return k == KEY_ESC || k == 3;
    }

    var ok_count: i64 = 0;
    var kbuf: u8[>..] = [];
    var hbuf: u8[>..] = [];
    var pfbuf: u8[>..] = [];
    for &pc in t.app.eco.providers {
        let m_sel = if strcasecmp_ascii(pc.id, orig_prov) == 0 {
            orig_mod[..]
        } else {
            first_model_for_provider(t.app.eco, pc.id)
        };
        if m_sel.len == 0 { continue; }
        if !ecosystem_resolve_api_key(t.app.eco, pc.id, kbuf, hbuf, pfbuf) && pc.env_key.len > 0 {
            continue;
        }
        let m_buf = str(m_sel);
        let pid_buf = str(pc.id);
        set_cap_str(t.app.provider_id, pid_buf);
        set_cap_str(t.app.model, m_buf);
        t.is_streaming = true;
        t.stream_content.clear();
        t.stream_reasoning.clear();
        t.stream_tool_note.clear();
        render_frame(t);

        var opts = ChatOpts {
            stream: t.app.stream,
            reasoning: t.app.reasoning_enabled,
            tools_enabled: false,
            temperature: -1.0,
            max_tokens: 0,
            tools_schema_json: ""
        };
        var rc: u8[>..] = [];
        var rr: u8[>..] = [];
        var rrr: u8[>..] = [];
        var rtc: u8[>..] = [];
        var resp = ChatResponse {
            content: rc,
            reasoning: rr,
            reasoning_raw_json: rrr,
            tool_calls_json: rtc,
            ..
        };
        if provider_chat(t.app.eco, pid_buf, m_buf, t.app.session, opts, resp, on_delta, on_cancel) {
            session_add_msg(t.app.session, Role.Assistant, pid_buf, m_buf,
                            resp.content, resp.reasoning, resp.reasoning_raw_json,
                            "", "", "", "", "",
                            resp.prompt_tokens, resp.completion_tokens, resp.latency_ms);
            ok_count += 1;
        } else {
            set_status(t, true, str("Swarm ", pid_buf, " error: ",
                                    resp.error[..min(resp.error.len, 200)]));
        }
        t.is_streaming = false;
        if resp.cancelled { break; }
    }

    set_cap_str(t.app.provider_id, orig_prov);
    set_cap_str(t.app.model, orig_mod);
    if ok_count > 0 {
        set_status(t, false, str("Swarm complete: ", ok_count,
                                 " provider responses saved to context"));
    }
}

fn parse_inline_add_model(t: TuiCtx&, arg: const u8[:]) -> bool {
    let toks = words(arg);
    if toks.len < 2 { return false; }
    let prov = toks[0];
    let mod_id = toks[1];
    let pc = ecosystem_find_provider(t.app.eco, prov);

    var mc = ModelCfg { .. };
    set_cap_str(mc.provider_id, prov);
    set_cap_str(mc.id, mod_id);
    set_cap_str(mc.name, mod_id);
    mc.stream = if pc { pc.default_stream } else { true };
    mc.tools = if pc { pc.default_tools } else { true };
    mc.reasoning = if pc { pc.default_reasoning } else { true };
    set_cap_str(mc.reasoning_mode, if pc { pc.reasoning_mode[..] } else { "none" });
    set_cap_str(mc.reasoning_effort, if pc { pc.reasoning_effort[..] } else { "high" });
    mc.preserve_reasoning_details = if pc { pc.preserve_reasoning_details } else { false };
    mc.temperature = if pc { pc.default_temperature } else { -1.0 };
    mc.top_p = if pc { pc.default_top_p } else { -1.0 };
    mc.max_tokens = if pc { pc.default_max_tokens } else { 4096 };

    for i in 2..toks.len {
        let tok = toks[i];
        if starts_with(tok, "alias=") { set_cap_str(mc.alias, tok[6..]); }
        else if starts_with(tok, "url=") { set_cap_str(mc.chat_url, tok[4..]); }
        else if starts_with(tok, "stream=") {
            let v, ok = parse_int(tok[7..]);
            if ok { mc.stream = v != 0; }
        } else if starts_with(tok, "tools=") {
            let v, ok = parse_int(tok[6..]);
            if ok { mc.tools = v != 0; }
        } else if starts_with(tok, "reasoning=") {
            let v, ok = parse_int(tok[10..]);
            if ok { mc.reasoning = v != 0; }
        } else if starts_with(tok, "vision=") {
            let v, ok = parse_int(tok[7..]);
            if ok { mc.vision = v != 0; }
        }
    }

    if !ecosystem_save_model(t.app.eco, mc, "") { return false; }
    switch_to_model(t, mc.provider_id, mc.id);
    return true;
}

fn parse_inline_add_provider(t: TuiCtx&, arg: const u8[:]) -> bool {
    let toks = words(arg);
    if toks.len < 2 { return false; }
    var p = ProviderCfg { .. };
    set_cap_str(p.id, toks[0]);
    set_cap_str(p.name, toks[0]);
    set_cap_str(p.chat_url, toks[1]);
    set_cap_str(p.auth_header, "Authorization");
    set_cap_str(p.auth_prefix, "Bearer ");
    set_cap_str(p.reasoning_mode, "none");
    set_cap_str(p.reasoning_effort, "high");

    for i in 2..toks.len {
        let tok = toks[i];
        if starts_with(tok, "env=") { set_cap_str(p.env_key, tok[4..]); }
        else if starts_with(tok, "models_url=") { set_cap_str(p.models_url, tok[11..]); }
        else if starts_with(tok, "reasoning_mode=") { set_cap_str(p.reasoning_mode, tok[15..]); }
    }

    if !ecosystem_save_provider(t.app.eco, p) { return false; }
    if p.env_key.len > 0 {
        ecosystem_set_api_key(t.app.eco, p.id, str("$", p.env_key));
    }
    set_status(t, false, str("Saved provider '", p.id, "' -> ",
                             t.app.base_dir, "/providers/", p.id, ".json"));
    return true;
}

fn handle_slash_command(t: TuiCtx&, cmd_line: const u8[:]) -> bool {
    let sp = find(cmd_line, " ");
    let cmd = if sp >= 0 { cmd_line[..sp] } else { cmd_line };
    let arg = if sp >= 0 { trim_start(cmd_line[sp + 1..]) } else { "" };

    if cmd == "/quit" || cmd == "/exit" || cmd == "/q" { return true; }
    if cmd == "/help" || cmd == "/?" {
        t.modal = ModalKind.Help;
        return false;
    }
    if cmd == "/reload" {
        ecosystem_load(t.app.eco, t.app.base_dir);
        if !t.app.system_overridden {
            session_set_system_prompt(t.app.session, t.app.eco.default_instructions);
        }
        set_status(t, false, str("Reloaded ", t.app.base_dir, " (",
                                 t.app.eco.providers.len, " providers, ",
                                 t.app.eco.models.len, " models)"));
        return false;
    }
    if cmd == "/reset-defaults" {
        ecosystem_write_defaults(t.app.base_dir, true);
        ecosystem_load(t.app.eco, t.app.base_dir);
        set_status(t, false, str("Reset default providers, models, and MANUAL.md in ", t.app.base_dir));
        return false;
    }
    if cmd == "/config" {
        check_hot_reload(t, false);
        t.modal = ModalKind.Config;
        t.modal_scroll = 0;
        return false;
    }
    if cmd == "/add-model" {
        if arg.len == 0 {
            init_wizard(t);
        } else if !parse_inline_add_model(t, arg) {
            set_status(t, true, "Usage: /add-model <provider> <model_id> [alias=x] [url=...] [stream=0|1] [tools=0|1]");
        }
        return false;
    }
    if cmd == "/add-provider" {
        if arg.len == 0 || !parse_inline_add_provider(t, arg) {
            set_status(t, true, "Usage: /add-provider <id> <chat_url> [env=VAR] [models_url=URL]");
        }
        return false;
    }
    if cmd == "/set-key" {
        let ksp = find(arg, " ");
        if arg.len == 0 || ksp <= 0 {
            set_status(t, true, "Usage: /set-key <provider_id> <api_key_or_$ENV_VAR>");
            return false;
        }
        let pid = arg[..ksp];
        let tok = trim_start(arg[ksp + 1..]);
        if ecosystem_set_api_key(t.app.eco, pid, tok) {
            set_status(t, false, str("Updated ", t.app.base_dir, "/api.json for '", pid, "'"));
        } else {
            set_status(t, true, "Failed to update api.json");
        }
        return false;
    }
    if cmd == "/model" || cmd == "/models" {
        check_hot_reload(t, false);
        if cmd == "/models" && arg == "refresh" {
            var err: u8[>..] = [];
            set_status(t, false, str("Refreshing live models from ", t.app.provider_id, "..."));
            render_frame(t);
            if catalog_refresh_provider(t.app.eco, t.app.provider_id, err) {
                set_status(t, false, str("Refreshed catalog (", t.app.eco.models.len, " total models)"));
            } else {
                set_status(t, true, str("Refresh failed: ", err));
            }
            return false;
        }
        if arg == "add" {
            init_wizard(t);
            return false;
        }
        if arg.len == 0 {
            t.modal = ModalKind.Model;
            t.modal_filter.clear();
            t.modal_prov_idx = -1;
            t.modal_sel = 0;
            t.modal_scroll = 0;
        } else {
            let m = ecosystem_find_model(t.app.eco, arg, t.app.provider_id);
            if m {
                if !ecosystem_provider_has_auth(t.app.eco, m.provider_id) {
                    set_status(t, true, str("Locked: no token for '", m.provider_id, "' in ",
                                            t.app.base_dir, "/api.json (/set-key ", m.provider_id, " <token>)"));
                    return false;
                }
                switch_to_model(t, m.provider_id, m.id);
            } else {
                let col_pos = find(arg, ":");
                if col_pos > 0 {
                    switch_to_model(t, arg[..col_pos], arg[col_pos + 1..]);
                } else {
                    switch_to_model(t, t.app.provider_id, arg);
                }
            }
        }
        return false;
    }
    if cmd == "/provider" {
        check_hot_reload(t, false);
        if arg.len == 0 {
            set_status(t, true, "Usage: /provider <provider_id>");
            return false;
        }
        let p = ecosystem_find_provider(t.app.eco, arg);
        if !p {
            set_status(t, true, str("Unknown provider '", arg, "' (check ",
                                    t.app.base_dir, "/providers/ or /add-provider)"));
            return false;
        }
        if !ecosystem_provider_has_auth(t.app.eco, p.id) {
            set_status(t, true, str("Locked: no token for '", p.id, "' in ",
                                    t.app.base_dir, "/api.json (/set-key ", p.id, " <token>)"));
            return false;
        }
        let m = first_model_for_provider(t.app.eco, p.id);
        switch_to_model(t, p.id, if m.len > 0 { m } else { t.app.model[..] });
        return false;
    }
    if cmd == "/context" || cmd == "/ctx" {
        t.modal = ModalKind.Context;
        t.ctx_raw_mode = arg == "raw";
        t.modal_scroll = 0;
        return false;
    }
    if cmd == "/sessions" {
        open_sessions_modal(t);
        return false;
    }
    if cmd == "/new" || cmd == "/clear" {
        let sys = str(t.app.session.system_prompt);
        session_new(t.app.session, t.app.base_dir, "", t.app.provider_id, t.app.model, sys);
        t.scroll_off = 0;
        set_status(t, false, str("Started new transparent session: ", t.app.session.jsonl_path));
        return false;
    }
    if cmd == "/fork" {
        var f_sys: u8[>..] = [];
        var f_ar: u8[>..] = [];
        var f_ms: Msg[>..] = [];
        var forked = Session { system_prompt: f_sys, arena: f_ar, msgs: f_ms, .. };
        if session_fork(t.app.session, forked, arg) {
            let sid = str(forked.session_id);
            session_load(t.app.session, t.app.base_dir, sid);
            set_status(t, false, str("Forked context to ", t.app.session.jsonl_path));
        } else {
            set_status(t, true, "Failed to fork session");
        }
        return false;
    }
    if cmd == "/rewind" {
        if arg.len == 0 {
            set_status(t, true, "Usage: /rewind <keep_message_count>");
            return false;
        }
        let keep, ok = parse_int(arg);
        if ok && session_rewind(t.app.session, keep) {
            set_status(t, false, str("Rewound context to ", keep, " messages"));
        } else {
            set_status(t, true, str("Invalid rewind count (0..", t.app.session.msgs.len, ")"));
        }
        return false;
    }
    if cmd == "/export" {
        let target = if arg.len > 0 && arg != "md" { arg } else { "" };
        if session_export_md(t.app.session, target) {
            set_status(t, false, str("Exported Markdown transcript to ", t.app.session.md_path));
        } else {
            set_status(t, true, "Export failed");
        }
        return false;
    }
    if cmd == "/attach" {
        if arg.len == 0 {
            set_status(t, true, "Usage: /attach <image.png|jpg|webp>");
            return false;
        }
        if posix_access_read(arg) == 0 {
            set_status(t, true, str("Cannot read image '", arg, "'"));
            return false;
        }
        set_cap_str(t.app.attached_image, arg);
        set_status(t, false, str("Attached image: ", arg));
        return false;
    }
    if cmd == "/detach" {
        t.app.attached_image.clear();
        set_status(t, false, "Cleared image attachment");
        return false;
    }
    if cmd == "/system" {
        if arg.len == 0 {
            let sys = if t.app.session.system_prompt.len > 0 {
                t.app.session.system_prompt[..min(t.app.session.system_prompt.len, 200)]
            } else {
                "(none)"
            };
            set_status(t, false, str("System (", t.app.eco.instructions_path, "): ", sys));
        } else if arg == "reset" {
            t.app.system_overridden = false;
            ecosystem_load(t.app.eco, t.app.base_dir);
            session_set_system_prompt(t.app.session, t.app.eco.default_instructions);
            set_status(t, false, str("Reset system prompt from ", t.app.eco.instructions_path));
        } else {
            t.app.system_overridden = true;
            session_set_system_prompt(t.app.session, arg);
            set_status(t, false, "Overrode session system prompt (/system reset to use instructions.md)");
        }
        return false;
    }
    if cmd == "/stream" {
        t.app.stream = !t.app.stream;
        set_status(t, false, str("Global streaming: ", if t.app.stream { "on" } else { "off" }));
        return false;
    }
    if cmd == "/tools" {
        t.app.tools_enabled = !t.app.tools_enabled;
        set_status(t, false, str("Global tools: ", if t.app.tools_enabled { "on" } else { "off" }));
        return false;
    }
    if cmd == "/reasoning" {
        t.app.reasoning_enabled = !t.app.reasoning_enabled;
        t.app.show_reasoning = t.app.reasoning_enabled;
        set_status(t, false, str("Global reasoning: ", if t.app.reasoning_enabled { "on" } else { "off" }));
        return false;
    }
    if cmd == "/auto" {
        t.app.auto_approve = !t.app.auto_approve;
        set_status(t, false, str("Tool auto-approve: ", if t.app.auto_approve { "on" } else { "off" }));
        return false;
    }
    if cmd == "/swarm" {
        if arg.len == 0 {
            set_status(t, true, "Usage: /swarm <prompt to send across configured providers>");
            return false;
        }
        run_swarm_query(t, arg);
        return false;
    }
    set_status(t, true, str("Unknown command '", cmd, "' — try /help"));
    return false;
}

fn autocomplete_input(t: TuiCtx&) {
    let cmds = [
        "/model ", "/models ", "/add-model", "/add-provider ", "/set-key ",
        "/config", "/reload", "/provider ", "/context", "/sessions",
        "/new", "/fork ", "/rewind ", "/export md", "/attach ", "/detach",
        "/swarm ", "/system ", "/stream", "/tools", "/reasoning", "/auto", "/help", "/quit"
    ];
    if t.input.len == 0 || t.input[0] != '/' { return; }
    for c in cmds {
        if starts_with(c, t.input) {
            set_cap_str(t.input, c);
            t.in_cur = t.input.len;
            return;
        }
    }
}

fn submit_input(t: TuiCtx&) -> bool {
    if t.input.len == 0 { return false; }
    if t.hist_count < 64 {
        set_cap_str(t.history[t.hist_count], t.input);
        t.hist_count += 1;
    }
    t.hist_pos = t.hist_count;

    let submitted = str(t.input);
    t.input.clear();
    t.in_cur = 0;
    t.status_note.clear();

    if submitted[0] == '/' {
        return handle_slash_command(t, submitted);
    }

    check_hot_reload(t, false);

    let img_path = str(t.app.attached_image);
    let img_mime = if img_path.len > 0 { guess_image_mime(img_path) } else { "" };
    session_add_msg(t.app.session, Role.User, "user", "local", submitted,
                    "", "", img_path, img_mime);
    t.app.attached_image.clear();

    t.is_streaming = true;
    t.auto_follow = true;
    t.stream_content.clear();
    t.stream_reasoning.clear();
    t.stream_tool_note.clear();
    render_frame(t);

    fn on_delta(kind: DeltaKind, text: const u8[:]) {
        match kind {
            Content => append_capped(t.stream_content, text),
            Reasoning => append_capped(t.stream_reasoning, text),
            Status => {},
        }
        t.auto_follow = true;
        render_frame(t);
    }
    fn on_cancel() -> bool {
        if posix_poll_sigwinch() != 0 { render_frame(t); }
        let k = read_key_timeout(0);
        return k == KEY_ESC || k == 3;
    }
    fn on_confirm(tool_name: const u8[:], summary: const u8[:]) -> bool {
        return tui_confirm_tool_modal(t, tool_name, summary);
    }
    fn on_event(kind: const u8[:], tool_name: const u8[:], detail: const u8[:]) {
        if kind == "call" {
            let note = str("running ", tool_name, "(", detail[..min(detail.len, 120)], ")...");
            set_cap_str(t.stream_tool_note, note);
        } else {
            t.stream_tool_note.clear();
            t.stream_content.clear();
            t.stream_reasoning.clear();
        }
        render_frame(t);
    }

    var opts = ChatOpts {
        stream: t.app.stream,
        reasoning: t.app.reasoning_enabled,
        tools_enabled: t.app.tools_enabled,
        temperature: -1.0,
        max_tokens: 0,
        tools_schema_json: ""
    };
    var err: u8[>..] = [];
    let ok = agent_run_turn(
        t.app.eco, t.app.session, t.app.provider_id, t.app.model,
        opts, t.app.auto_approve, err, on_delta, on_cancel, on_confirm, on_event);
    t.is_streaming = false;
    if !ok && err.len > 0 {
        set_status(t, true, err[..min(err.len, 300)]);
    } else {
        set_status(t, false, str("Saved turn to ", t.app.session.jsonl_path,
                                 " (", t.app.session.msgs.len, " msgs)"));
    }
    return false;
}

fn wiz_append_char<A>(buf: A&, k: i32) {
    if k == KEY_BACKSPACE {
        if buf.len > 0 { buf.pop(); }
    } else if k >= 32 && k < 127 && buf.len < buf.cap {
        buf.push(k as! u8);
    }
}

fn handle_modal_key(t: TuiCtx&, k: i32) {
    if k == KEY_ESC || k == 3 {
        t.modal = ModalKind.None;
        return;
    }
    match t.modal {
        Help => {
            if k == KEY_ENTER || k == 'q' { t.modal = ModalKind.None; }
        },
        Config => {
            if k == KEY_UP || k == 'k' || k == KEY_MOUSE_UP {
                if t.modal_scroll > 0 { t.modal_scroll -= 1; }
            } else if k == KEY_DOWN || k == 'j' || k == KEY_MOUSE_DOWN {
                t.modal_scroll += 1;
            } else if k == 'r' || k == 'R' {
                ecosystem_load(t.app.eco, t.app.base_dir);
                if !t.app.system_overridden {
                    session_set_system_prompt(t.app.session, t.app.eco.default_instructions);
                }
                set_status(t, false, str("Hot-reloaded ", t.app.base_dir));
            }
        },
        AddModel => {
            if k == KEY_UP {
                if t.wiz_field > 0 { t.wiz_field -= 1; }
            } else if k == KEY_DOWN || k == KEY_TAB {
                t.wiz_field = (t.wiz_field + 1) % 9;
            } else if k == KEY_ENTER || (k == ' ' && t.wiz_field >= 4) {
                if t.wiz_field == 4 { t.wiz_stream = !t.wiz_stream; }
                else if t.wiz_field == 5 { t.wiz_tools = !t.wiz_tools; }
                else if t.wiz_field == 6 { t.wiz_reasoning = !t.wiz_reasoning; }
                else if t.wiz_field == 7 { t.wiz_vision = !t.wiz_vision; }
                else if t.wiz_field == 8 || (k == KEY_ENTER && t.wiz_id.len > 0 && t.wiz_prov.len > 0) {
                    if t.wiz_prov.len == 0 || t.wiz_id.len == 0 {
                        set_status(t, true, "Provider ID and Model ID are required");
                    } else {
                        let pc = ecosystem_find_provider(t.app.eco, t.wiz_prov);
                        var mc = ModelCfg { .. };
                        set_cap_str(mc.provider_id, t.wiz_prov);
                        set_cap_str(mc.id, t.wiz_id);
                        set_cap_str(mc.name, t.wiz_id);
                        set_cap_str(mc.alias, t.wiz_alias);
                        set_cap_str(mc.chat_url, t.wiz_url);
                        mc.stream = t.wiz_stream;
                        mc.tools = t.wiz_tools;
                        mc.reasoning = t.wiz_reasoning;
                        mc.vision = t.wiz_vision;
                        set_cap_str(mc.reasoning_mode, if pc { pc.reasoning_mode[..] } else { "none" });
                        set_cap_str(mc.reasoning_effort, if pc { pc.reasoning_effort[..] } else { "high" });
                        mc.preserve_reasoning_details = if pc { pc.preserve_reasoning_details } else { false };
                        mc.temperature = if pc { pc.default_temperature } else { -1.0 };
                        mc.top_p = if pc { pc.default_top_p } else { -1.0 };
                        mc.max_tokens = if pc { pc.default_max_tokens } else { 4096 };
                        if ecosystem_save_model(t.app.eco, mc, "") {
                            switch_to_model(t, mc.provider_id, mc.id);
                            t.modal = ModalKind.None;
                        } else {
                            set_status(t, true, "Failed to save model JSON");
                        }
                    }
                } else if k == KEY_ENTER {
                    t.wiz_field = (t.wiz_field + 1) % 9;
                }
            } else {
                if t.wiz_field == 0 { wiz_append_char(t.wiz_prov, k); }
                else if t.wiz_field == 1 { wiz_append_char(t.wiz_id, k); }
                else if t.wiz_field == 2 { wiz_append_char(t.wiz_alias, k); }
                else if t.wiz_field == 3 { wiz_append_char(t.wiz_url, k); }
            }
        },
        Model => {
            var idxs: i64[>..] = [];
            collect_filtered_models(t, idxs);
            if k == KEY_UP || k == KEY_MOUSE_UP {
                if t.modal_sel > 0 { t.modal_sel -= 1; }
            } else if k == KEY_DOWN || k == KEY_MOUSE_DOWN {
                if t.modal_sel + 1 < idxs.len { t.modal_sel += 1; }
            } else if k == KEY_TAB {
                t.modal_prov_idx += 1;
                if t.modal_prov_idx >= t.app.eco.providers.len { t.modal_prov_idx = -1; }
                t.modal_sel = 0;
                t.modal_scroll = 0;
            } else if k == 1 {
                init_wizard(t);
            } else if k == 19 || k == 20 {
                if idxs.len > 0 && t.modal_sel < idxs.len {
                    var m = t.app.eco.models[idxs[t.modal_sel]];
                    if k == 19 { m.stream = !m.stream; }
                    else { m.tools = !m.tools; }
                    ecosystem_save_model(t.app.eco, m, m.source_file);
                    let flag_str = if k == 19 {
                        if m.stream { "stream:on" } else { "stream:off" }
                    } else {
                        if m.tools { "tools:on" } else { "tools:off" }
                    };
                    set_status(t, false, str("Updated ", m.id, " (", flag_str, ") -> saved to ", m.source_file));
                }
            } else if k == 18 {
                let target = if t.modal_prov_idx >= 0 && t.modal_prov_idx < t.app.eco.providers.len {
                    t.app.eco.providers[t.modal_prov_idx].id[..]
                } else {
                    t.app.provider_id[..]
                };
                var err: u8[>..] = [];
                if catalog_refresh_provider(t.app.eco, target, err) {
                    set_status(t, false, str("Fetched live ", target, " models (",
                                             t.app.eco.models.len, " total)"));
                } else {
                    set_status(t, true, str("Refresh failed: ", err));
                }
            } else if k == KEY_ENTER {
                if idxs.len > 0 && t.modal_sel < idxs.len {
                    let m = t.app.eco.models[idxs[t.modal_sel]];
                    if !ecosystem_provider_has_auth(t.app.eco, m.provider_id) {
                        set_status(t, true, str("Locked: no token for '", m.provider_id, "' in ",
                                                t.app.base_dir, "/api.json (/set-key ", m.provider_id, " <token>)"));
                        return;
                    }
                    switch_to_model(t, m.provider_id, m.id);
                }
                t.modal = ModalKind.None;
            } else if k == KEY_BACKSPACE {
                if t.modal_filter.len > 0 { t.modal_filter.pop(); }
                t.modal_sel = 0;
                t.modal_scroll = 0;
            } else if k >= 32 && k < 127 && t.modal_filter.len < t.modal_filter.cap {
                t.modal_filter.push(k as! u8);
                t.modal_sel = 0;
                t.modal_scroll = 0;
            }
        },
        Context => {
            if k == KEY_UP || k == 'k' || k == KEY_MOUSE_UP {
                if t.modal_scroll > 0 { t.modal_scroll -= 1; }
            } else if k == KEY_DOWN || k == 'j' || k == KEY_MOUSE_DOWN {
                t.modal_scroll += 1;
            } else if k == KEY_PGUP {
                t.modal_scroll -= 10;
                if t.modal_scroll < 0 { t.modal_scroll = 0; }
            } else if k == KEY_PGDN {
                t.modal_scroll += 10;
            } else if k == 'v' || k == 'V' {
                t.ctx_raw_mode = !t.ctx_raw_mode;
                t.modal_scroll = 0;
            } else if k == 'm' || k == 'M' {
                if session_export_md(t.app.session, "") {
                    set_status(t, false, str("Exported Markdown to ", t.app.session.md_path));
                }
                t.modal = ModalKind.None;
            }
        },
        Sessions => {
            if k == KEY_UP || k == KEY_MOUSE_UP {
                if t.modal_sel > 0 { t.modal_sel -= 1; }
            } else if k == KEY_DOWN || k == KEY_MOUSE_DOWN {
                if t.modal_sel + 1 < t.sess_list.len { t.modal_sel += 1; }
            } else if k == 'n' || k == 'N' {
                let sys = str(t.app.session.system_prompt);
                session_new(t.app.session, t.app.base_dir, "", t.app.provider_id, t.app.model, sys);
                t.scroll_off = 0;
                t.modal = ModalKind.None;
                set_status(t, false, str("New session: ", t.app.session.jsonl_path));
            } else if k == KEY_ENTER {
                if t.sess_list.len > 0 && t.modal_sel < t.sess_list.len {
                    let si = t.sess_list[t.modal_sel];
                    if session_load(t.app.session, t.app.base_dir, si.jsonl_path) {
                        if t.app.session.active_provider.len > 0 {
                            set_cap_str(t.app.provider_id, t.app.session.active_provider);
                        }
                        if t.app.session.active_model.len > 0 {
                            set_cap_str(t.app.model, t.app.session.active_model);
                        }
                        t.scroll_off = 0;
                        t.auto_follow = true;
                        set_status(t, false, str("Loaded session ", si.session_id,
                                                 " (", t.app.session.msgs.len, " msgs)"));
                    }
                }
                t.modal = ModalKind.None;
            }
        },
        None => {},
    }
}

fn input_insert_byte(t: TuiCtx&, b: u8) {
    if t.input.len >= t.input.cap { return; }
    let cur = t.in_cur;
    let old_len = t.input.len;
    t.input.resize(old_len + 1, 0);
    var i = old_len;
    while i > cur {
        t.input[i] = t.input[i - 1];
        i -= 1;
    }
    t.input[cur] = b;
    t.in_cur += 1;
}

fn input_delete_range(t: TuiCtx&, start: i64, count: i64) {
    if count <= 0 || start < 0 || start + count > t.input.len { return; }
    let new_len = t.input.len - count;
    for i in start..new_len {
        t.input[i] = t.input[i + count];
    }
    t.input.resize(new_len);
}

fn tui_run(app: AppState&) -> i32 {
    var t = TuiCtx {
        app: app,
        ..
    };

    if posix_enable_raw_mode() != 0 { return -1; }
    t.raw_enabled = true;

    render_frame(t);
    var should_quit = false;
    while !should_quit {
        if posix_poll_sigwinch() != 0 {
            render_frame(t);
        }
        let k = read_key_timeout(100);
        if k == KEY_NONE { continue; }

        let in_modal = match t.modal { None => false, _ => true };
        if in_modal {
            handle_modal_key(t, k);
            render_frame(t);
            continue;
        }

        if k == 4 && t.input.len == 0 {
            should_quit = true;
        } else if k == 3 {
            t.input.clear();
            t.in_cur = 0;
            set_status(t, false, "Cleared input (Ctrl+D or /quit to exit)");
        } else if k == 15 {
            check_hot_reload(t, true);
            t.modal = ModalKind.Model;
            t.modal_filter.clear();
            t.modal_prov_idx = -1;
            t.modal_sel = 0;
            t.modal_scroll = 0;
        } else if k == KEY_PGUP || k == 21 {
            t.auto_follow = false;
            t.scroll_off += 8;
        } else if k == KEY_PGDN {
            t.scroll_off -= 8;
            if t.scroll_off <= 0 {
                t.scroll_off = 0;
                t.auto_follow = true;
            }
        } else if k == KEY_MOUSE_UP {
            t.auto_follow = false;
            t.scroll_off += 3;
        } else if k == KEY_MOUSE_DOWN {
            t.scroll_off -= 3;
            if t.scroll_off <= 0 {
                t.scroll_off = 0;
                t.auto_follow = true;
            }
        } else if k == KEY_ENTER {
            should_quit = submit_input(t);
        } else if k == KEY_TAB {
            autocomplete_input(t);
        } else if k == KEY_BACKSPACE {
            if t.in_cur > 0 {
                var prev = t.in_cur - 1;
                while prev > 0 && (t.input[prev] & 0xC0) == 0x80 { prev -= 1; }
                let diff = t.in_cur - prev;
                input_delete_range(t, prev, diff);
                t.in_cur = prev;
            }
        } else if k == KEY_DEL {
            if t.in_cur < t.input.len {
                let adv, _ = utf8_next(t.input, t.in_cur);
                input_delete_range(t, t.in_cur, adv);
            }
        } else if k == KEY_LEFT {
            if t.in_cur > 0 {
                t.in_cur -= 1;
                while t.in_cur > 0 && (t.input[t.in_cur] & 0xC0) == 0x80 {
                    t.in_cur -= 1;
                }
            }
        } else if k == KEY_RIGHT {
            if t.in_cur < t.input.len {
                let adv, _ = utf8_next(t.input, t.in_cur);
                t.in_cur += adv;
            }
        } else if k == KEY_HOME || k == 1 {
            t.in_cur = 0;
        } else if k == KEY_END || k == 5 {
            t.in_cur = t.input.len;
        } else if k == 11 {
            t.input.resize(t.in_cur);
        } else if k == KEY_UP {
            if t.hist_pos > 0 {
                t.hist_pos -= 1;
                set_cap_str(t.input, t.history[t.hist_pos]);
                t.in_cur = t.input.len;
            }
        } else if k == KEY_DOWN {
            if t.hist_pos + 1 < t.hist_count {
                t.hist_pos += 1;
                set_cap_str(t.input, t.history[t.hist_pos]);
                t.in_cur = t.input.len;
            } else {
                t.hist_pos = t.hist_count;
                t.input.clear();
                t.in_cur = 0;
            }
        } else if k >= 32 && k < 256 {
            input_insert_byte(t, k as! u8);
        }
        render_frame(t);
    }

    posix_disable_raw_mode();
    t.raw_enabled = false;
    return 0;
}
