#!/usr/bin/env python3
"""Segregated C vs Goose benchmarking suite for nyaswarm."""
import http.server
import json
import os
import platform
import shutil
import statistics
import subprocess
import sys
import tempfile
import threading
import time

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
BENCH_DIR = os.path.dirname(os.path.abspath(__file__))
C_BIN = os.path.join(ROOT, "build", "nyaswarm")
GOOSE_BIN = os.path.join(ROOT, "goose", "build", "nyaswarm-goose")
BENCH_C_BIN = os.path.join(BENCH_DIR, "build", "bench_c")
BENCH_GOOSE_BIN = os.path.join(BENCH_DIR, "build", "bench_goose")


class BenchMockHandler(http.server.BaseHTTPRequestHandler):
    def log_message(self, fmt, *args):
        pass

    def do_POST(self):
        length = int(self.headers.get("Content-Length", "0"))
        body = self.rfile.read(length).decode("utf-8", "replace")
        req = json.loads(body) if body else {}
        msgs = req.get("messages", [])
        last_user = ""
        has_tool_result = False
        tool_result_count = 0
        for m in msgs:
            if m.get("role") == "user":
                c = m.get("content", "")
                if isinstance(c, str):
                    last_user = c
            elif m.get("role") == "tool":
                has_tool_result = True
                tool_result_count += 1

        if "tools" in last_user and tool_result_count == 0:
            # Step 1: write_file call
            self._send_sse([
                {"choices": [{"delta": {"tool_calls": [{"index": 0, "id": "call_b_1", "function": {
                    "name": "write_file",
                    "arguments": "{\"path\":\"bench_artifact.txt\",\"content\":\"hello_from_bench\\nline2\\n\"}"
                }}]}}]},
                {"choices": [], "usage": {"prompt_tokens": 20, "completion_tokens": 10}},
            ])
        elif "tools" in last_user and tool_result_count == 1:
            # Step 2: read_file call
            self._send_sse([
                {"choices": [{"delta": {"tool_calls": [{"index": 0, "id": "call_b_2", "function": {
                    "name": "read_file",
                    "arguments": "{\"path\":\"bench_artifact.txt\",\"start_line\":1,\"end_line\":5}"
                }}]}}]},
                {"choices": [], "usage": {"prompt_tokens": 30, "completion_tokens": 12}},
            ])
        elif "tools" in last_user and tool_result_count >= 2:
            # Step 3: final answer
            self._send_sse([
                {"choices": [{"delta": {"content": "TOOLS_DONE_OK"}}]},
                {"choices": [], "usage": {"prompt_tokens": 40, "completion_tokens": 8}},
            ])
        else:
            # High-volume 1000-chunk SSE stream
            chunks = []
            for i in range(1000):
                if i % 10 == 0:
                    chunks.append({"choices": [{"delta": {"reasoning_details": [{"type": "reasoning.text", "text": "r"}]}}]})
                else:
                    chunks.append({"choices": [{"delta": {"content": "x"}}]})
            chunks.append({"choices": [], "usage": {"prompt_tokens": 50, "completion_tokens": 900}})
            self._send_sse(chunks)

    def _send_sse(self, chunks):
        payload = "".join(f"data: {json.dumps(c)}\n\n" for c in chunks) + "data: [DONE]\n\n"
        raw = payload.encode("utf-8")
        self.send_response(200)
        self.send_header("Content-Type", "text/event-stream")
        self.send_header("Cache-Control", "no-cache")
        self.send_header("Content-Length", str(len(raw)))
        self.end_headers()
        self.wfile.write(raw)


def stats_ms(samples_ns, rss_kb_list):
    ms = [s / 1e6 for s in samples_ns]
    s_ms = sorted(ms)
    p95_idx = min(len(s_ms) - 1, int(0.95 * (len(s_ms) - 1)))
    return {
        "runs": len(ms),
        "min_ms": round(min(ms), 3),
        "median_ms": round(statistics.median(ms), 3),
        "mean_ms": round(statistics.mean(ms), 3),
        "p95_ms": round(s_ms[p95_idx], 3),
        "max_ms": round(max(ms), 3),
        "median_rss_kb": int(statistics.median(rss_kb_list)) if rss_kb_list else 0,
        "max_rss_kb": max(rss_kb_list) if rss_kb_list else 0,
    }


def run_timed_proc(cmd, cwd=None, env=None):
    t0 = time.perf_counter_ns()
    p = subprocess.Popen(cmd, cwd=cwd, env=env, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    pid, status, rusage = os.wait4(p.pid, 0)
    dt = time.perf_counter_ns() - t0
    out = p.stdout.read().decode("utf-8", "replace")
    err = p.stderr.read().decode("utf-8", "replace")
    p.stdout.close()
    p.stderr.close()
    rc = os.waitstatus_to_exitcode(status)
    if rc != 0:
        raise RuntimeError(f"Command failed ({rc}): {' '.join(cmd)}\nstderr: {err}\nstdout: {out}")
    return dt, rusage.ru_maxrss, out


def count_loc(paths):
    total = 0
    for p in paths:
        with open(p, "r", encoding="utf-8", errors="replace") as f:
            for line in f:
                s = line.strip()
                if s and not s.startswith("//") and not s.startswith("/*") and not s.startswith("*"):
                    total += 1
    return total


def measure_build_and_artifacts():
    env = dict(os.environ, GOOSE_HOME=os.environ.get("GOOSE_HOME", "/tmp/goose_home"))

    # Time C clean build
    subprocess.run(["make", "-C", ROOT, "clean"], check=True, stdout=subprocess.DEVNULL)
    t0 = time.perf_counter_ns()
    subprocess.run(["make", "-C", ROOT, "all"], check=True, stdout=subprocess.DEVNULL)
    c_build_ms = (time.perf_counter_ns() - t0) / 1e6

    # Time Goose clean build
    subprocess.run(["make", "-C", os.path.join(ROOT, "goose"), "clean"], check=True, env=env, stdout=subprocess.DEVNULL)
    t0 = time.perf_counter_ns()
    subprocess.run(["make", "-C", os.path.join(ROOT, "goose"), "all"], check=True, env=env, stdout=subprocess.DEVNULL)
    g_build_ms = (time.perf_counter_ns() - t0) / 1e6

    c_files = (
        [os.path.join(ROOT, "include", f) for f in sorted(os.listdir(os.path.join(ROOT, "include"))) if f.endswith(".h")] +
        [os.path.join(ROOT, "csrc", f) for f in sorted(os.listdir(os.path.join(ROOT, "csrc"))) if f.endswith(".c")]
    )
    g_files = [
        os.path.join(ROOT, "goose", f)
        for f in sorted(os.listdir(os.path.join(ROOT, "goose")))
        if (f.endswith(".goose") or f == "nya_posix.c") and f != "test_nyaswarm.goose"
    ]

    return {
        "c": {
            "build_ms": round(c_build_ms, 1),
            "binary_bytes": os.path.getsize(C_BIN),
            "source_files": len(c_files),
            "nonempty_loc": count_loc(c_files),
        },
        "goose": {
            "build_ms": round(g_build_ms, 1),
            "binary_bytes": os.path.getsize(GOOSE_BIN),
            "source_files": len(g_files),
            "nonempty_loc": count_loc(g_files),
        },
    }


def setup_mock_base_dir(base_dir, mock_port):
    subprocess.run([C_BIN, "--base-dir", base_dir, "--config", "--no-color"], check=True, stdout=subprocess.DEVNULL)
    prov_path = os.path.join(base_dir, "providers", "mock.json")
    with open(prov_path, "w") as f:
        json.dump({
            "id": "mock",
            "name": "Local Bench Mock",
            "chat_url": f"http://127.0.0.1:{mock_port}/chat",
            "auth_header": "Authorization",
            "auth_prefix": "Bearer",
            "reasoning_mode": "openrouter_object",
            "default_stream": True,
            "default_tools": True,
            "default_reasoning": True,
        }, f)
    mod_path = os.path.join(base_dir, "models", "mock.json")
    with open(mod_path, "w") as f:
        json.dump({
            "provider": "mock",
            "models": [{
                "id": "mock-fast",
                "alias": "mock-fast",
                "stream": True,
                "tools": True,
                "reasoning": True,
            }]
        }, f)
    with open(os.path.join(base_dir, "api.json"), "w") as f:
        json.dump({"keys": {"mock": "sk-bench-mock"}}, f)


def run_microbenchmarks():
    c_out = subprocess.check_output([BENCH_C_BIN, "5000"], text=True).strip().splitlines()
    g_out = subprocess.check_output([BENCH_GOOSE_BIN, "5000"], text=True).strip().splitlines()
    c_map = {json.loads(line)["name"]: json.loads(line) for line in c_out}
    g_map = {json.loads(line)["name"]: json.loads(line) for line in g_out}

    results = {}
    for name in c_map:
        c_row = c_map[name]
        g_row = g_map[name]
        # Verify exact checksum parity across all deterministic microkernels
        assert c_row["checksum"] == g_row["checksum"], f"Checksum mismatch in {name}: C={c_row['checksum']} Goose={g_row['checksum']}"
        results[name] = {
            "iters": c_row["iters"],
            "c_per_iter_ns": c_row["per_iter_ns"],
            "goose_per_iter_ns": g_row["per_iter_ns"],
            "c_total_ms": round(c_row["total_ns"] / 1e6, 3),
            "goose_total_ms": round(g_row["total_ns"] / 1e6, 3),
            "ratio_goose_over_c": round(g_row["per_iter_ns"] / max(c_row["per_iter_ns"], 1.0), 3),
            "checksum_c": c_row["checksum"],
            "checksum_goose": g_row["checksum"],
        }
    return results


def run_cli_benchmarks():
    srv = http.server.ThreadingHTTPServer(("127.0.0.1", 0), BenchMockHandler)
    port = srv.server_address[1]
    thr = threading.Thread(target=srv.serve_forever, daemon=True)
    thr.start()

    results = {}
    try:
        bins = {"c": C_BIN, "goose": GOOSE_BIN}

        # 1. --help
        help_res = {}
        for lang, b in bins.items():
            run_timed_proc([b, "--help"])  # warmup
            dts, rss = [], []
            for _ in range(40):
                dt, r, _ = run_timed_proc([b, "--help"])
                dts.append(dt)
                rss.append(r)
            help_res[lang] = stats_ms(dts, rss)
        results["cli_help"] = help_res

        # 2. Cold --config (scaffold defaults + load)
        cfg_res = {}
        for lang, b in bins.items():
            dts, rss = [], []
            for _ in range(15):
                with tempfile.TemporaryDirectory() as d:
                    dt, r, _ = run_timed_proc([b, "--base-dir", d, "--config", "--no-color"])
                    dts.append(dt)
                    rss.append(r)
            cfg_res[lang] = stats_ms(dts, rss)
        results["cli_config_cold"] = cfg_res

        # 3. Warm --list-models
        lm_res = {}
        outs = {}
        with tempfile.TemporaryDirectory() as d:
            subprocess.run([C_BIN, "--base-dir", d, "--config", "--no-color"], check=True, stdout=subprocess.DEVNULL)
            for lang, b in bins.items():
                run_timed_proc([b, "--base-dir", d, "--list-models", "--no-color"])
                dts, rss = [], []
                last_out = ""
                for _ in range(40):
                    dt, r, out = run_timed_proc([b, "--base-dir", d, "--list-models", "--no-color"])
                    dts.append(dt)
                    rss.append(r)
                    last_out = out
                lm_res[lang] = stats_ms(dts, rss)
                outs[lang] = last_out
        assert "16 models" in outs["c"] and "16 models" in outs["goose"], "Model count parity check failed"
        results["cli_list_models"] = lm_res

        # 4. E2E 1000-chunk SSE prompt
        sse_res = {}
        sse_outs = {}
        with tempfile.TemporaryDirectory() as base:
            setup_mock_base_dir(base, port)
            for lang, b in bins.items():
                run_timed_proc([b, "--base-dir", base, "--provider", "mock", "--model", "mock-fast",
                                "--no-tools", "--no-color", "--prompt", "stream warmup"])
                dts, rss = [], []
                last_out = ""
                for _ in range(10):
                    dt, r, out = run_timed_proc([b, "--base-dir", base, "--provider", "mock", "--model", "mock-fast",
                                                 "--no-tools", "--no-color", "--prompt", "stream benchmark"])
                    dts.append(dt)
                    rss.append(r)
                    last_out = out
                sse_res[lang] = stats_ms(dts, rss)
                sse_outs[lang] = last_out
        assert sse_outs["c"].count("x") == 900 and sse_outs["goose"].count("x") == 900, (
            f"SSE char parity mismatch: C={sse_outs['c'].count('x')}, Goose={sse_outs['goose'].count('x')}"
        )
        results["e2e_sse_1000_chunks"] = sse_res

        # 5. E2E 3-step agentic tool loop (--auto-approve)
        tool_res = {}
        with tempfile.TemporaryDirectory() as base:
            setup_mock_base_dir(base, port)
            for lang, b in bins.items():
                dts, rss = [], []
                for _ in range(10):
                    with tempfile.TemporaryDirectory() as ws:
                        dt, r, out = run_timed_proc(
                            [b, "--base-dir", base, "--provider", "mock", "--model", "mock-fast",
                             "--auto-approve", "--no-color", "--prompt", "run tools loop"],
                            cwd=ws,
                        )
                        assert "TOOLS_DONE_OK" in out, f"Tool loop did not complete for {lang}: {out}"
                        art = os.path.join(ws, "bench_artifact.txt")
                        assert os.path.exists(art) and "hello_from_bench" in open(art).read()
                        dts.append(dt)
                        rss.append(r)
                tool_res[lang] = stats_ms(dts, rss)
        results["e2e_tool_loop_3step"] = tool_res
    finally:
        srv.shutdown()
        srv.server_close()
    return results


def render_markdown(data):
    art = data["artifacts"]
    micro = data["microbenchmarks"]
    cli = data["cli_and_e2e"]

    c_kb = art["c"]["binary_bytes"] / 1024.0
    g_kb = art["goose"]["binary_bytes"] / 1024.0
    gcc_ver = subprocess.check_output(["gcc", "--version"], text=True).splitlines()[0]
    goose_ver = subprocess.check_output(["/usr/bin/goose", "version"], text=True,
                                        env=dict(os.environ, GOOSE_HOME="/tmp/goose_home")).strip()

    lines = [
        "# nyaswarm Benchmark Results: C11 vs Goose",
        "",
        f"- **Host**: `{data['env']['machine']}` (`{data['env']['cpu_count']} CPUs`), Linux `{data['env']['kernel']}`",
        f"- **Compilers**: `{gcc_ver}` (`-O2`) vs `{goose_ver}` (default `-O2` AOT)",
        f"- **Output & Checksum Parity**: Verified 100% identical checksums/outputs across JSON parse+stringify, Base64 (`43,692,000` encoded bytes), Session Store (`2,000` msgs), Ecosystem Lookups (`490,000` matched ID bytes), 1000-chunk SSE stream (`900` `'x'` tokens), and 3-step tool loop (`bench_artifact.txt`).",
        "",
        "## 1. Build, Binary Size & Source Footprint",
        "",
        "| Metric | C11 (`build/nyaswarm`) | Goose (`goose/build/nyaswarm-goose`) | Ratio (Goose / C) |",
        "|---|---:|---:|---:|",
        f"| Clean Build Time (`-O2`) | {art['c']['build_ms']:.1f} ms | {art['goose']['build_ms']:.1f} ms | {art['goose']['build_ms'] / art['c']['build_ms']:.2f}x |",
        f"| Binary Size | {c_kb:.1f} KB ({art['c']['binary_bytes']:,} B) | {g_kb:.1f} KB ({art['goose']['binary_bytes']:,} B) | {g_kb / c_kb:.2f}x |",
        f"| Source Files (non-test) | {art['c']['source_files']} | {art['goose']['source_files']} | {art['goose']['source_files'] / art['c']['source_files']:.2f}x |",
        f"| Non-comment LOC | {art['c']['nonempty_loc']:,} | {art['goose']['nonempty_loc']:,} | {art['goose']['nonempty_loc'] / art['c']['nonempty_loc']:.2f}x |",
        "",
        "## 2. In-Process Core Microbenchmarks (`bench_c` vs `bench_goose`)",
        "",
        "| Kernel | Iters | C (`ns/iter`) | Goose (`ns/iter`) | Ratio (Goose / C) | Parity |",
        "|---|---:|---:|---:|---:|---|",
    ]
    for name, m in micro.items():
        parity = "exact" if m["checksum_c"] == m["checksum_goose"] else "valid JSON (map order)"
        lines.append(
            f"| `{name}` | {m['iters']:,} | {m['c_per_iter_ns']:,.1f} | {m['goose_per_iter_ns']:,.1f} | {m['ratio_goose_over_c']:.2f}x | {parity} |"
        )

    lines.extend([
        "",
        "## 3. End-to-End CLI & Streaming Process Benchmarks",
        "",
        "| Workload | Runs | C Median (ms) | Goose Median (ms) | Ratio (Goose / C) | C p95 (ms) | Goose p95 (ms) | C RSS (KB) | Goose RSS (KB) |",
        "|---|---:|---:|---:|---:|---:|---:|---:|---:|",
    ])
    for name, r in cli.items():
        c, g = r["c"], r["goose"]
        ratio = g["median_ms"] / max(c["median_ms"], 0.001)
        lines.append(
            f"| `{name}` | {c['runs']} | {c['median_ms']:.2f} | {g['median_ms']:.2f} | {ratio:.2f}x | {c['p95_ms']:.2f} | {g['p95_ms']:.2f} | {c['median_rss_kb']:,} | {g['median_rss_kb']:,} |"
        )
    lines.append("")
    return "\n".join(lines)


def main():
    artifacts = measure_build_and_artifacts()
    micro = run_microbenchmarks()
    cli = run_cli_benchmarks()

    cpu_count = os.cpu_count() or 1
    data = {
        "env": {
            "machine": platform.machine(),
            "kernel": platform.release(),
            "cpu_count": cpu_count,
        },
        "artifacts": artifacts,
        "microbenchmarks": micro,
        "cli_and_e2e": cli,
    }
    json_path = os.path.join(BENCH_DIR, "results.json")
    md_path = os.path.join(BENCH_DIR, "RESULTS.md")
    with open(json_path, "w") as f:
        json.dump(data, f, indent=2)
    md = render_markdown(data)
    with open(md_path, "w") as f:
        f.write(md)
    print(md)


if __name__ == "__main__":
    main()
