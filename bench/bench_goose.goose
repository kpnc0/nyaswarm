import std;
import os;
import json;
import base64;
import goose from "../goose";

let SAMPLE_JSON = "{\"id\":\"chatcmpl-987654321\",\"object\":\"chat.completion.chunk\",\"created\":1760000000,\"model\":\"deepseek/deepseek-v4.1-flash-1017\",\"choices\":[{\"index\":0,\"delta\":{\"role\":\"assistant\",\"content\":\"The quick brown fox jumps over the lazy dog with 100% determinism.\",\"reasoning_details\":[{\"type\":\"reasoning.text\",\"text\":\"Analyzing step 1 -> step 2 -> step 3 cleanly.\"}],\"tool_calls\":[{\"index\":0,\"id\":\"call_abc_1\",\"type\":\"function\",\"function\":{\"name\":\"search_text\",\"arguments\":\"{\\\"pattern\\\":\\\"nyaswarm\\\",\\\"path\\\":\\\".\\\"}\"}}]},\"finish_reason\":null}],\"usage\":{\"prompt_tokens\":128,\"completion_tokens\":64,\"total_tokens\":192}}";

fn make_temp_dir(prefix: const u8[:], out: u8[..512]&) {
    var tmp: u8[>..] = [];
    if posix_mkdtemp(prefix, tmp) != 0 {
        abort("posix_mkdtemp failed");
    }
    set_cap_str(out, tmp);
}

fn bench_json(iters: i64) {
    var out: u8[>..] = [];

    for i in 50 {
        var doc: json::Node[>..] = [];
        var dec: u8[>..] = [];
        let n, _ = json::parse(SAMPLE_JSON, doc, dec);
        if n {
            out.clear();
            assert(n);
            j_stringify(n, out, false, 0);
        }
    }

    var checksum: i64 = 0;
    let t0 = clock_ns();
    for i in iters {
        var doc: json::Node[>..] = [];
        var dec: u8[>..] = [];
        let n, err = json::parse(SAMPLE_JSON, doc, dec);
        guard n else {
            write_stderr(str("json parse failed: ", err, "\n"));
            exit(1);
        }
        out.clear();
        assert(n);
        j_stringify(n, out, false, 0);
        checksum += out.len;
    }
    let dt = clock_ns() - t0;
    let per_iter = (dt * 1.0) / iters;
    var line: u8[>..] = [];
    format(line, "{\"name\":\"json_parse_stringify\",\"iters\":", iters,
           ",\"total_ns\":", dt, ",\"per_iter_ns\":");
    format_f64_2(line, per_iter);
    format(line, ",\"checksum\":", checksum, "}");
    print(line);
}

fn bench_base64(iters: i64) {
    let sz: i64 = 65536;
    var raw: u8[>..] = [];
    raw.resize(sz, 0);
    for i in sz {
        raw[i] = ((i * 131 + 17) & 0xFF) as! u8;
    }
    var out: u8[>..] = [];

    for i in 10 {
        out.clear();
        base64::encode(out, raw);
    }

    var checksum: i64 = 0;
    let t0 = clock_ns();
    for i in iters {
        out.clear();
        base64::encode(out, raw);
        checksum += out.len;
    }
    let dt = clock_ns() - t0;
    let per_iter = (dt * 1.0) / iters;
    var line: u8[>..] = [];
    format(line, "{\"name\":\"base64_encode_64k\",\"iters\":", iters,
           ",\"total_ns\":", dt, ",\"per_iter_ns\":");
    format_f64_2(line, per_iter);
    format(line, ",\"checksum\":", checksum, "}");
    print(line);
}

fn bench_store(iters: i64) {
    var dir: u8[..512] = [];
    make_temp_dir("/tmp/nyaswarm_bench_goose_store_", dir);

    var checksum: i64 = 0;
    let t0 = clock_ns();
    for it in iters {
        var s_sys: u8[>..] = [];
        var s_ar: u8[>..] = [];
        var s_ms: Msg[>..] = [];
        var s = Session { system_prompt: s_sys, arena: s_ar, msgs: s_ms, .. };
        session_init(s, dir);
        let sid = str("bench_", it);
        if !session_new(s, dir, sid, "openrouter", "deepseek/deepseek-v4.1-flash-1017", "Sys benchmark") {
            write_stderr("session_new failed\n");
            exit(1);
        }
        for m in 100 {
            session_add_msg(s, Role.User, "user", "local",
                            "Prompt message payload for JSONL append benchmark.");
        }

        var l_sys: u8[>..] = [];
        var l_ar: u8[>..] = [];
        var l_ms: Msg[>..] = [];
        var loaded = Session { system_prompt: l_sys, arena: l_ar, msgs: l_ms, .. };
        session_init(loaded, dir);
        if !session_load(loaded, dir, sid) {
            write_stderr("session_load failed\n");
            exit(1);
        }
        session_export_md(loaded, "");
        checksum += loaded.msgs.len;
    }
    let dt = clock_ns() - t0;
    remove_tree_best_effort(dir);
    let per_iter = (dt * 1.0) / iters;
    var line: u8[>..] = [];
    format(line, "{\"name\":\"store_jsonl_100msgs_roundtrip\",\"iters\":", iters,
           ",\"total_ns\":", dt, ",\"per_iter_ns\":");
    format_f64_2(line, per_iter);
    format(line, ",\"checksum\":", checksum, "}");
    print(line);
}

fn bench_config(iters: i64) {
    var dir: u8[..512] = [];
    make_temp_dir("/tmp/nyaswarm_bench_goose_cfg_", dir);

    {
        var e_inst: u8[>..] = [];
        var e_ar: u8[>..] = [];
        var e_provs: ProviderCfg[>..] = [];
        var e_mods: ModelCfg[>..] = [];
        var e_keys: ApiEntry[>..] = [];
        var seed = Ecosystem {
            default_instructions: e_inst,
            arena: e_ar,
            providers: e_provs,
            models: e_mods,
            api_keys: e_keys,
            ..
        };
        ecosystem_init(seed, dir[..]);
        ecosystem_load(seed, dir[..]);
    }

    var checksum: i64 = 0;
    let t0 = clock_ns();
    for it in iters {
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
        if !ecosystem_load(eco, dir[..]) {
            write_stderr("eco_load failed\n");
            exit(1);
        }
        for k in 1000 {
            let q = if (k & 1) != 0 { "qwen" } else { "deepseek/deepseek-v4.1-flash-1017" };
            let m = ecosystem_find_model(eco, q, "openrouter");
            if m { checksum += m.id.len; }
        }
    }
    let dt = clock_ns() - t0;
    remove_tree_best_effort(dir);
    let per_iter = (dt * 1.0) / iters;
    var line: u8[>..] = [];
    format(line, "{\"name\":\"ecosystem_load_1k_lookups\",\"iters\":", iters,
           ",\"total_ns\":", dt, ",\"per_iter_ns\":");
    format_f64_2(line, per_iter);
    format(line, ",\"checksum\":", checksum, "}");
    print(line);
}

fn parse_pos_i64(s: const u8[:]) -> i64 {
    var acc: i64 = 0;
    for c in s {
        if c < '0' || c > '9' { return 0; }
        acc = acc * 10 + (c - '0');
    }
    return acc;
}

fn main() {
    var j_iters: i64 = 5000;
    if arg_count() > 1 {
        var a: u8[>..] = [];
        arg(1, a);
        let v = parse_pos_i64(a);
        if v > 0 { j_iters = v; }
    }
    bench_json(j_iters);
    bench_base64(500);
    bench_store(20);
    bench_config(20);
}
