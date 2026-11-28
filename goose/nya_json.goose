import std;
import json;

// ---- JSON Node accessors over stdlib json ----

fn j_get_str(obj: json::Node?, key: const u8[:]) -> const u8[:], bool {
    let m = json::member(obj, key);
    return json::as_string(m);
}

fn j_get_i64(obj: json::Node?, key: const u8[:], def: i64) -> i64 {
    let m = json::member(obj, key);
    guard m else { return def; }
    let iv, iok = json::as_i64(m);
    if iok { return iv; }
    let fv, fok = json::as_f64(m);
    if fok { return fv as! i64; }
    return def;
}

fn j_get_f64(obj: json::Node?, key: const u8[:], def: f64) -> f64 {
    let m = json::member(obj, key);
    let v, ok = json::as_f64(m);
    if ok { return v; }
    return def;
}

fn j_get_bool(obj: json::Node?, key: const u8[:], def: bool) -> bool {
    let m = json::member(obj, key);
    let v, ok = json::as_bool(m);
    if ok { return v; }
    return def;
}

fn j_is_array(n: json::Node?) -> bool {
    guard n else { return false; }
    return match n.val {
        Arr => true,
        _ => false,
    };
}

fn j_is_obj(n: json::Node?) -> bool {
    guard n else { return false; }
    return match n.val {
        Obj => true,
        _ => false,
    };
}

fn j_arr_len(arr: json::Node?) -> i64 {
    guard arr else { return 0; }
    return match arr.val {
        Arr a => a.count,
        _ => 0,
    };
}

fn j_arr_get(arr: json::Node?, idx: i64) -> json::Node? {
    guard arr else { return null; }
    if idx < 0 { return null; }
    let is_arr = j_is_array(arr);
    if !is_arr { return null; }
    var cur = arr.first;
    var i: i64 = 0;
    while cur {
        if i == idx { return cur; }
        i += 1;
        cur .= cur.next;
    }
    return null;
}

fn j_stringify_indent(out: u8[>..]&, indent: i64) {
    for i in indent { out.append("  "); }
}

recursive fn j_stringify(n: json::Node&, out: u8[>..]&, pretty: bool, indent: i64) {
    match n.val {
        Null => out.append("null"),
        Bool b => json::format_bool(out, b.v),
        Int iv => json::format_int(out, iv.v),
        Num nv => json::format_number(out, nv.v),
        Str sv => json::format_string(out, sv.s),
        Arr a => {
            if a.count == 0 { out.append("[]"); return; }
            out.push('[');
            var cur = n.first;
            var first = true;
            while cur {
                if !first { out.push(','); }
                first = false;
                if pretty {
                    out.push('\n');
                    j_stringify_indent(out, indent + 1);
                }
                j_stringify(cur, out, pretty, indent + 1);
                cur .= cur.next;
            }
            if pretty {
                out.push('\n');
                j_stringify_indent(out, indent);
            }
            out.push(']');
        },
        Obj o => {
            if o.count == 0 { out.append("{}"); return; }
            out.push('{');
            var cur = n.first;
            var first = true;
            while cur {
                if !first { out.push(','); }
                first = false;
                if pretty {
                    out.push('\n');
                    j_stringify_indent(out, indent + 1);
                }
                json::format_key(out, cur.key);
                if pretty { out.push(' '); }
                j_stringify(cur, out, pretty, indent + 1);
                cur .= cur.next;
            }
            if pretty {
                out.push('\n');
                j_stringify_indent(out, indent);
            }
            out.push('}');
        },
    }
}
