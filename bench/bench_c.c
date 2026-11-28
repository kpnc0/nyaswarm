#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "nya_buf.h"
#include "nya_json.h"
#include "nya_store.h"
#include "nya_config.h"

static int64_t now_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000000000LL + (int64_t)ts.tv_nsec;
}

static void rm_tree_tmp(const char *path) {
    char cmd[768];
    snprintf(cmd, sizeof(cmd), "rm -rf '%s'", path);
    if (system(cmd) != 0) {}
}

static const char *SAMPLE_JSON =
    "{\"id\":\"chatcmpl-987654321\",\"object\":\"chat.completion.chunk\","
    "\"created\":1760000000,\"model\":\"deepseek/deepseek-v4.1-flash-1017\","
    "\"choices\":[{\"index\":0,\"delta\":{\"role\":\"assistant\","
    "\"content\":\"The quick brown fox jumps over the lazy dog with 100% determinism.\","
    "\"reasoning_details\":[{\"type\":\"reasoning.text\",\"text\":\"Analyzing step 1 -> step 2 -> step 3 cleanly.\"}],"
    "\"tool_calls\":[{\"index\":0,\"id\":\"call_abc_1\",\"type\":\"function\","
    "\"function\":{\"name\":\"search_text\",\"arguments\":\"{\\\"pattern\\\":\\\"nyaswarm\\\",\\\"path\\\":\\\".\\\"}\"}}]},"
    "\"finish_reason\":null}],"
    "\"usage\":{\"prompt_tokens\":128,\"completion_tokens\":64,\"total_tokens\":192}}";

static void bench_json(int iters) {
    char err[256];
    nya_buf out;
    nya_buf_init(&out);

    /* Warmup */
    for (int i = 0; i < 50; i++) {
        nya_json_val *n = nya_json_parse(SAMPLE_JSON, err, sizeof(err));
        if (n) {
            nya_buf_clear(&out);
            nya_json_stringify(n, &out, 0, 0);
            nya_json_free(n);
        }
    }

    uint64_t checksum = 0;
    int64_t t0 = now_ns();
    for (int i = 0; i < iters; i++) {
        nya_json_val *n = nya_json_parse(SAMPLE_JSON, err, sizeof(err));
        if (!n) { fprintf(stderr, "json parse failed: %s\n", err); exit(1); }
        nya_buf_clear(&out);
        nya_json_stringify(n, &out, 0, 0);
        checksum += (uint64_t)out.len;
        nya_json_free(n);
    }
    int64_t dt = now_ns() - t0;
    nya_buf_free(&out);
    printf("{\"name\":\"json_parse_stringify\",\"iters\":%d,\"total_ns\":%lld,\"per_iter_ns\":%.2f,\"checksum\":%llu}\n",
           iters, (long long)dt, (double)dt / (double)iters, (unsigned long long)checksum);
}

static void bench_base64(int iters) {
    size_t sz = 65536;
    uint8_t *raw = (uint8_t *)malloc(sz);
    for (size_t i = 0; i < sz; i++) raw[i] = (uint8_t)((i * 131 + 17) & 0xFF);
    nya_buf out;
    nya_buf_init(&out);

    for (int i = 0; i < 10; i++) {
        nya_buf_clear(&out);
        nya_buf_append_base64(&out, raw, sz);
    }

    uint64_t checksum = 0;
    int64_t t0 = now_ns();
    for (int i = 0; i < iters; i++) {
        nya_buf_clear(&out);
        nya_buf_append_base64(&out, raw, sz);
        checksum += (uint64_t)out.len;
    }
    int64_t dt = now_ns() - t0;
    nya_buf_free(&out);
    free(raw);
    printf("{\"name\":\"base64_encode_64k\",\"iters\":%d,\"total_ns\":%lld,\"per_iter_ns\":%.2f,\"checksum\":%llu}\n",
           iters, (long long)dt, (double)dt / (double)iters, (unsigned long long)checksum);
}

static void bench_store(int iters) {
    char dir_tmpl[] = "/tmp/nyaswarm_bench_c_store_XXXXXX";
    char *dir = mkdtemp(dir_tmpl);
    if (!dir) { perror("mkdtemp"); exit(1); }

    uint64_t checksum = 0;
    int64_t t0 = now_ns();
    for (int it = 0; it < iters; it++) {
        nya_session s;
        nya_session_init(&s, dir);
        char sid[64];
        snprintf(sid, sizeof(sid), "bench_%d", it);
        if (nya_session_new(&s, dir, sid, "openrouter", "deepseek/deepseek-v4.1-flash-1017", "Sys benchmark") != 0) {
            fprintf(stderr, "session_new failed\n"); exit(1);
        }
        for (int m = 0; m < 100; m++) {
            nya_msg msg;
            memset(&msg, 0, sizeof(msg));
            msg.role = NYA_ROLE_USER;
            msg.provider = "user";
            msg.model = "local";
            msg.content = "Prompt message payload for JSONL append benchmark.";
            nya_session_add_msg(&s, &msg);
        }
        nya_session_free(&s);

        nya_session loaded;
        nya_session_init(&loaded, dir);
        if (nya_session_load(&loaded, dir, sid) != 0) {
            fprintf(stderr, "session_load failed\n"); exit(1);
        }
        nya_session_export_md(&loaded, NULL);
        checksum += (uint64_t)loaded.msg_count;
        nya_session_free(&loaded);
    }
    int64_t dt = now_ns() - t0;
    rm_tree_tmp(dir);
    printf("{\"name\":\"store_jsonl_100msgs_roundtrip\",\"iters\":%d,\"total_ns\":%lld,\"per_iter_ns\":%.2f,\"checksum\":%llu}\n",
           iters, (long long)dt, (double)dt / (double)iters, (unsigned long long)checksum);
}

static void bench_config(int iters) {
    char dir_tmpl[] = "/tmp/nyaswarm_bench_c_cfg_XXXXXX";
    char *dir = mkdtemp(dir_tmpl);
    if (!dir) { perror("mkdtemp"); exit(1); }

    /* Pre-populate defaults once so benchmark measures config load + 1000 lookups */
    nya_ecosystem seed;
    nya_ecosystem_init(&seed, dir);
    if (nya_ecosystem_load(&seed, dir) != 0) { fprintf(stderr, "seed eco_load failed\n"); exit(1); }
    nya_ecosystem_free(&seed);

    uint64_t checksum = 0;
    int64_t t0 = now_ns();
    for (int it = 0; it < iters; it++) {
        nya_ecosystem eco;
        nya_ecosystem_init(&eco, dir);
        if (nya_ecosystem_load(&eco, dir) != 0) {
            fprintf(stderr, "eco_load failed\n"); exit(1);
        }
        for (int k = 0; k < 1000; k++) {
            const char *q = (k & 1) ? "qwen" : "deepseek/deepseek-v4.1-flash-1017";
            const nya_model_cfg *m = nya_ecosystem_find_model(&eco, q, "openrouter");
            if (m) checksum += strlen(m->id);
        }
        nya_ecosystem_free(&eco);
    }
    int64_t dt = now_ns() - t0;
    rm_tree_tmp(dir);
    printf("{\"name\":\"ecosystem_load_1k_lookups\",\"iters\":%d,\"total_ns\":%lld,\"per_iter_ns\":%.2f,\"checksum\":%llu}\n",
           iters, (long long)dt, (double)dt / (double)iters, (unsigned long long)checksum);
}

int main(int argc, char **argv) {
    int j_iters = 5000;
    int b_iters = 500;
    int s_iters = 20;
    int c_iters = 20;
    if (argc > 1 && atoi(argv[1]) > 0) j_iters = atoi(argv[1]);
    bench_json(j_iters);
    bench_base64(b_iters);
    bench_store(s_iters);
    bench_config(c_iters);
    return 0;
}
