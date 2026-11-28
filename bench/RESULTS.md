# nyaswarm Benchmark Results: C11 vs Goose

- **Host**: `x86_64` (`12 CPUs`), Linux `7.2.2_1`
- **Compilers**: `gcc (GCC) 14.2.1 20250405` (`-O2`) vs `goose runtime 4d3da949e563` (default `-O2` AOT)
- **Output & Checksum Parity**: Verified 100% identical checksums/outputs across JSON parse+stringify, Base64 (`43,692,000` encoded bytes), Session Store (`2,000` msgs), Ecosystem Lookups (`490,000` matched ID bytes), 1000-chunk SSE stream (`900` `'x'` tokens), and 3-step tool loop (`bench_artifact.txt`).

## 1. Build, Binary Size & Source Footprint

| Metric | C11 (`build/nyaswarm`) | Goose (`goose/build/nyaswarm-goose`) | Ratio (Goose / C) |
|---|---:|---:|---:|
| Clean Build Time (`-O2`) | 2422.5 ms | 9784.2 ms | 4.04x |
| Binary Size | 166.9 KB (170,904 B) | 488.5 KB (500,232 B) | 2.93x |
| Source Files (non-test) | 16 | 10 | 0.62x |
| Non-comment LOC | 6,707 | 6,038 | 0.90x |

## 2. In-Process Core Microbenchmarks (`bench_c` vs `bench_goose`)

| Kernel | Iters | C (`ns/iter`) | Goose (`ns/iter`) | Ratio (Goose / C) | Parity |
|---|---:|---:|---:|---:|---|
| `json_parse_stringify` | 5,000 | 18,705.8 | 1,586.5 | 0.09x | exact |
| `base64_encode_64k` | 500 | 47,143.4 | 58,280.4 | 1.24x | exact |
| `store_jsonl_100msgs_roundtrip` | 20 | 2,246,470.1 | 1,638,398.9 | 0.73x | exact |
| `ecosystem_load_1k_lookups` | 20 | 610,833.5 | 842,204.9 | 1.38x | exact |

## 3. End-to-End CLI & Streaming Process Benchmarks

| Workload | Runs | C Median (ms) | Goose Median (ms) | Ratio (Goose / C) | C p95 (ms) | Goose p95 (ms) | C RSS (KB) | Goose RSS (KB) |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| `cli_help` | 40 | 0.42 | 0.97 | 2.28x | 0.52 | 1.27 | 20,072 | 20,072 |
| `cli_config_cold` | 15 | 2.69 | 2.74 | 1.02x | 3.62 | 2.89 | 20,072 | 20,072 |
| `cli_list_models` | 40 | 1.83 | 1.71 | 0.94x | 2.10 | 1.87 | 20,072 | 20,072 |
| `e2e_sse_1000_chunks` | 10 | 17.87 | 19.84 | 1.11x | 18.15 | 20.57 | 21,160 | 21,476 |
| `e2e_tool_loop_3step` | 10 | 28.47 | 29.65 | 1.04x | 29.11 | 31.31 | 21,476 | 21,476 |
