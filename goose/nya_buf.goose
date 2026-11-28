import std;
import os;
import json;

// ---- Extern POSIX bindings (implemented in nya_posix.c) ----
extern fn posix_isatty(fd: i32) -> i32;
extern fn posix_enable_raw_mode() -> i32;
extern fn posix_disable_raw_mode();
extern fn posix_winsize(rows: i32&, cols: i32&);
extern fn posix_poll_sigwinch() -> i32;
extern fn posix_read_stdin_byte_timeout(timeout_ms: i32) -> i32;
extern fn posix_write_stdout_raw(data: const u8[:]);

extern fn posix_setenv(key: const u8[:], val: const u8[:], overwrite: i32) -> i32;
extern fn posix_unsetenv(key: const u8[:]) -> i32;
extern fn posix_now_iso(out: u8[>..]&);
extern fn posix_now_stamp(out: u8[>..]&);
extern fn posix_file_stat(path: const u8[:], mtime_sec: i64&, size_bytes: i64&,
                          is_dir: i32&, is_reg: i32&, is_link: i32&) -> i32;
extern fn posix_access_read(path: const u8[:]) -> i32;
extern fn posix_mkdtemp(prefix: const u8[:], out: u8[>..]&) -> i32;
extern fn posix_run_shell(cmd: const u8[:], out: u8[>..]&) -> i32;

extern fn posix_curl_start(cfg_lines: const u8[:], body: const u8[:], has_body: i32) -> i64;
extern fn posix_curl_poll(handle: i64, timeout_ms: i32, out_line: u8[>..]&, out_raw: u8[>..]&) -> i32;
extern fn posix_curl_cancel(handle: i64);
extern fn posix_curl_finish(handle: i64, err_out: u8[>..]&) -> i32;

// ---- Arena Span helper for storing variable-length strings in fixed structs ----
struct Span {
    off: i64 = 0,
    len: i64 = 0
}

fn arena_put(arena: u8[>..]&, s: const u8[:]) -> Span {
    if s.len <= 0 { return Span { off: 0, len: 0 }; }
    let off = arena.len;
    arena.append(s);
    return Span { off: off, len: s.len };
}

fn arena_get(arena: const u8[:], sp: Span) -> const u8[:] {
    if sp.len <= 0 || sp.off < 0 || sp.off + sp.len > arena.len { return ""; }
    return arena[sp.off .. sp.off + sp.len];
}

// ---- Fixed-capacity string helpers ----
fn set_cap_str<A>(dst: A&, src: const u8[:]) {
    dst.clear();
    let n = min(src.len, dst.cap);
    if n > 0 { dst.append(src[..n]); }
}

fn ascii_lower_byte(c: u8) -> u8 {
    if c >= 'A' && c <= 'Z' { return c + 32; }
    return c;
}

fn strcasecmp_ascii(a: const u8[:], b: const u8[:]) -> i64 {
    let n = min(a.len, b.len);
    for i in n {
        let ca = ascii_lower_byte(a[i]);
        let cb = ascii_lower_byte(b[i]);
        if ca != cb { return if ca < cb { -1 } else { 1 }; }
    }
    return a.len - b.len;
}

fn strcasestr_ascii(hay: const u8[:], needle: const u8[:]) -> i64 {
    if needle.len == 0 { return 0; }
    if needle.len > hay.len { return -1; }
    let limit = hay.len - needle.len + 1;
    for i in limit {
        var matched = true;
        for j in needle.len {
            if ascii_lower_byte(hay[i + j]) != ascii_lower_byte(needle[j]) {
                matched = false;
                break;
            }
        }
        if matched { return i; }
    }
    return -1;
}

fn ensure_dir_recursive(path: const u8[:]) -> bool {
    if path.len == 0 { return false; }
    var cur: u8[>..] = [];
    for i in path.len {
        let c = path[i];
        cur.push(c);
        if c == '/' && cur.len > 1 {
            let sub = cur[..cur.len - 1];
            if !is_dir(sub) {
                if !make_dir(sub) { return false; }
            }
        }
    }
    if !is_dir(cur) { return make_dir(cur); }
    return true;
}

fn load_env_file(path: const u8[:]) -> bool {
    var raw: u8[>..] = [];
    if !read_file(path, raw) { return false; }
    each_split(raw, '\n') { line_raw =>
        var line = line_raw;
        if line.len > 0 && line[line.len - 1] == '\r' {
            line = line[..line.len - 1];
        }
        line = trim(line);
        if starts_with(line, "export ") {
            line = trim_start(line[7..]);
        }
        if line.len > 0 && line[0] != '#' {
            let eq = find(line, "=");
            if eq > 0 {
                let k = line[..eq];
                let v = line[eq + 1..];
                let key = trim(k);
                var val = trim(v);
                if val.len >= 2 && ((val[0] == '"' && val[val.len - 1] == '"') ||
                                    (val[0] == '\'' && val[val.len - 1] == '\'')) {
                    val = val[1..val.len - 1];
                }
                if key.len > 0 { posix_setenv(key, val, 0); }
            }
        }
    };
    return true;
}

fn guess_image_mime(path: const u8[:]) -> const u8[:] {
    var dot: i64 = -1;
    var i = path.len - 1;
    while i >= 0 {
        if path[i] == '.' { dot = i; break; }
        if path[i] == '/' { break; }
        i--;
    }
    if dot < 0 { return ""; }
    let ext = path[dot..];
    if strcasecmp_ascii(ext, ".png") == 0 { return "image/png"; }
    if strcasecmp_ascii(ext, ".jpg") == 0 || strcasecmp_ascii(ext, ".jpeg") == 0 { return "image/jpeg"; }
    if strcasecmp_ascii(ext, ".webp") == 0 { return "image/webp"; }
    if strcasecmp_ascii(ext, ".gif") == 0 { return "image/gif"; }
    return "";
}

fn append_json_key_str(out: u8[>..]&, key: const u8[:], val: const u8[:]) {
    json::format_key(out, key);
    json::format_string(out, val);
}

fn format_f64_2(out: u8[>..]&, v: f64) {
    format_flt(out, v, 2);
}

fn format_f64_5(out: u8[>..]&, v: f64) {
    format_flt(out, v, 5);
}

fn remove_tree_best_effort(path: const u8[:]) {
    var cmd: u8[>..] = [];
    cmd.append("rm -rf '");
    for c in path {
        if c == '\'' { cmd.append("'\\''"); }
        else { cmd.push(c); }
    }
    cmd.push('\'');
    var dummy: u8[>..] = [];
    posix_run_shell(cmd, dummy);
}
