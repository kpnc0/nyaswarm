#define _POSIX_C_SOURCE 200809L
#include "nya_buf.h"
#include "nya_config.h"
#include "nya_json.h"
#include "nya_provider.h"
#include "nya_store.h"
#include "nya_tools.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int tests_run = 0;

#define RUN_TEST(fn) do { \
    printf("  [test] %-40s ... ", #fn); \
    fn(); \
    tests_run++; \
    printf("OK\n"); \
} while (0)

static void test_buf_and_base64(void) {
    nya_buf b;
    nya_buf_init(&b);
    nya_buf_append_json_str(&b, "hi \"nya\"\n\t\\");
    assert(strcmp(b.data, "\"hi \\\"nya\\\"\\n\\t\\\\\"") == 0);

    nya_buf_clear(&b);
    nya_buf_append_base64(&b, (const uint8_t *)"Man", 3);
    assert(strcmp(b.data, "TWFu") == 0);

    nya_buf_clear(&b);
    nya_buf_append_base64(&b, (const uint8_t *)"M", 1);
    assert(strcmp(b.data, "TQ==") == 0);

    nya_buf_free(&b);
}

static void test_json_parse_and_stringify(void) {
    char err[128];
    const char *src = "{\"ok\":true,\"n\":42,\"arr\":[1,\"a\\nb\",\"\\uD83D\\uDE3A\"],\"nil\":null}";
    nya_json_val *v = nya_json_parse(src, err, sizeof(err));
    assert(v != NULL);
    assert(nya_json_get_bool(v, "ok", 0) == 1);
    assert((int)nya_json_get_num(v, "n", 0) == 42);
    const nya_json_val *arr = nya_json_get(v, "arr");
    assert(nya_json_arr_len(arr) == 3);
    assert(strcmp(nya_json_arr_get(arr, 1)->u.string, "a\nb") == 0);
    assert(strcmp(nya_json_arr_get(arr, 2)->u.string, "\xF0\x9F\x98\xBA") == 0);

    nya_buf out;
    nya_buf_init(&out);
    assert(nya_json_stringify(v, &out, 0, 0) == 0);
    nya_json_val *v2 = nya_json_parse(out.data, err, sizeof(err));
    assert(v2 != NULL);
    assert(nya_json_get_bool(v2, "ok", 0) == 1);

    nya_buf_free(&out);
    nya_json_free(v);
    nya_json_free(v2);

    assert(nya_json_parse("{bad", err, sizeof(err)) == NULL);
}

static void test_store_roundtrip_switch_fork_rewind(void) {
    char tmpdir[] = "/tmp/nyaswarm_test_XXXXXX";
    assert(mkdtemp(tmpdir) != NULL);

    nya_session s;
    nya_session_init(&s, tmpdir);
    assert(nya_session_new(&s, tmpdir, "sess1", "openrouter",
                           "deepseek/deepseek-v4.1-flash-1017", "Be pink.") == 0);

    nya_msg m1 = {0};
    m1.role = NYA_ROLE_USER;
    m1.provider = "user";
    m1.model = "local";
    m1.content = "Hello nyaswarm";
    assert(nya_session_add_msg(&s, &m1) == 0);

    nya_msg m2 = {0};
    m2.role = NYA_ROLE_ASSISTANT;
    m2.provider = "openrouter";
    m2.model = "deepseek/deepseek-v4.1-flash-1017";
    m2.content = "Meow!";
    m2.reasoning = "Greeting user";
    m2.reasoning_raw_json = "[{\"type\":\"reasoning.text\",\"text\":\"Greeting user\"}]";
    m2.prompt_tokens = 12;
    m2.completion_tokens = 5;
    assert(nya_session_add_msg(&s, &m2) == 0);

    assert(nya_session_record_switch(&s, "groq", "qwen/qwen3.8-27b") == 0);
    assert(strcmp(s.active_provider, "groq") == 0);
    assert(strcmp(s.active_model, "qwen/qwen3.8-27b") == 0);

    nya_session loaded;
    nya_session_init(&loaded, tmpdir);
    assert(nya_session_load(&loaded, tmpdir, "sess1") == 0);
    assert(loaded.msg_count == 2);
    assert(strcmp(loaded.active_provider, "groq") == 0);
    assert(strcmp(loaded.active_model, "qwen/qwen3.8-27b") == 0);
    assert(strcmp(loaded.system_prompt, "Be pink.") == 0);
    assert(strcmp(loaded.msgs[1].reasoning, "Greeting user") == 0);
    assert(loaded.msgs[1].reasoning_raw_json != NULL);

    nya_session forked;
    nya_session_init(&forked, tmpdir);
    assert(nya_session_fork(&loaded, &forked, "sess1-fork") == 0);
    assert(forked.msg_count == 2);
    assert(nya_session_rewind(&forked, 1) == 0);
    assert(forked.msg_count == 1);

    char md_path[512];
    snprintf(md_path, sizeof(md_path), "%s/out.md", tmpdir);
    assert(nya_session_export_md(&loaded, md_path) == 0);
    char *md = NULL;
    size_t md_len = 0;
    assert(nya_load_file(md_path, &md, &md_len) == 0);
    assert(strstr(md, "Meow!") != NULL);
    free(md);

    nya_session_info *list = NULL;
    size_t cnt = 0;
    assert(nya_session_list(tmpdir, &list, &cnt) == 0);
    assert(cnt == 2);
    nya_session_list_free(list);

    nya_session_free(&s);
    nya_session_free(&loaded);
    nya_session_free(&forked);

    char cmd[600];
    snprintf(cmd, sizeof(cmd), "rm -rf %s", tmpdir);
    int rc = system(cmd);
    (void)rc;
}

static void test_ecosystem_defaults_and_hot_reload(void) {
    char tmpdir[] = "/tmp/nyaswarm_eco_XXXXXX";
    assert(mkdtemp(tmpdir) != NULL);

    nya_ecosystem eco;
    nya_ecosystem_init(&eco, tmpdir);
    assert(nya_ecosystem_load(&eco, tmpdir) == 0);

    /* Minimal defaults: instructions.md, MANUAL.md, and all default_provider_models */
    assert(eco.default_instructions != NULL && strstr(eco.default_instructions, "nyaswarm") != NULL);
    assert(eco.provider_count == 3);
    assert(eco.model_count == 16);

    char man_path[512];
    snprintf(man_path, sizeof(man_path), "%s/MANUAL.md", tmpdir);
    char *man = NULL;
    size_t man_len = 0;
    assert(nya_load_file(man_path, &man, &man_len) == 0 && strstr(man, "ASD-STE100") != NULL);
    free(man);

    /* Verify auth lock when token is unset vs set */
    unsetenv("NVIDIA_API_KEY");
    assert(nya_ecosystem_provider_has_auth(&eco, "nvidia") == 0);
    assert(nya_ecosystem_set_api_key(&eco, "nvidia", "nvapi-literal-test") == 0);
    assert(nya_ecosystem_provider_has_auth(&eco, "nvidia") == 1);

    /* Edit instructions.md and verify hot-reload picks it up */
    sleep(1); /* ensure st_mtime changes on coarse filesystems */
    const char *new_inst = "Always reply with pink sparkles.";
    assert(nya_write_file_atomic(eco.instructions_path, new_inst, strlen(new_inst)) == 0);
    int inst_reloaded = 0;
    assert(nya_ecosystem_reload_if_changed(&eco, &inst_reloaded) == 0);
    assert(inst_reloaded == 1);
    assert(eco.default_instructions != NULL && strcmp(eco.default_instructions, new_inst) == 0);

    const nya_model_cfg *d = nya_ecosystem_find_model(&eco, "deepseek", NULL);
    assert(d != NULL && strcmp(d->provider_id, "openrouter") == 0);
    const nya_model_cfg *q = nya_ecosystem_find_model(&eco, "qwen", NULL);
    assert(q != NULL && strcmp(q->provider_id, "groq") == 0);
    const nya_model_cfg *m = nya_ecosystem_find_model(&eco, "nvidia:mistral", NULL);
    assert(m != NULL && strcmp(m->provider_id, "nvidia") == 0);
    const nya_model_cfg *glm = nya_ecosystem_find_model(&eco, "glm", NULL);
    assert(glm != NULL && glm->stream == 0 && glm->tools == 0);
    const nya_model_cfg *emb = nya_ecosystem_find_model(&eco, "nemotron-embed", NULL);
    assert(emb != NULL && strcmp(emb->api_type, "embeddings") == 0);

    /* Save a custom provider & a non-streaming, tool-less custom model with URL override */
    nya_provider_cfg cp = {0};
    snprintf(cp.id, sizeof(cp.id), "custom_local");
    snprintf(cp.name, sizeof(cp.name), "Custom Local");
    snprintf(cp.chat_url, sizeof(cp.chat_url), "http://127.0.0.1:9999/v1/chat/completions");
    snprintf(cp.reasoning_mode, sizeof(cp.reasoning_mode), "none");
    cp.default_stream = 1;
    cp.default_tools = 1;
    cp.default_temperature = -1.0;
    cp.default_top_p = -1.0;
    assert(nya_ecosystem_save_provider(&eco, &cp) == 0);
    assert(nya_ecosystem_set_api_key(&eco, "custom_local", "literal_tok_123") == 0);

    const char *resolved = nya_ecosystem_resolve_api_key(&eco, "custom_local", NULL, NULL);
    assert(resolved != NULL && strcmp(resolved, "literal_tok_123") == 0);

    /* Drop a new model JSON file on disk (simulating user hot-edit) */
    char custom_mod_path[512];
    snprintf(custom_mod_path, sizeof(custom_mod_path), "%s/models/my_custom.json", tmpdir);
    const char *custom_json =
        "{\n"
        "  \"provider\": \"custom_local\",\n"
        "  \"models\": [\n"
        "    {\n"
        "      \"id\": \"tiny-nostream\",\n"
        "      \"alias\": \"tiny\",\n"
        "      \"chat_url\": \"https://override.example/v1/chat\",\n"
        "      \"stream\": false,\n"
        "      \"tools\": false,\n"
        "      \"reasoning\": false\n"
        "    }\n"
        "  ]\n"
        "}\n";
    assert(nya_write_file_atomic(custom_mod_path, custom_json, strlen(custom_json)) == 0);

    /* Wait 1s? No, file count changed so hash_stat_sig detects immediately! */
    int reloaded = 0;
    assert(nya_ecosystem_reload_if_changed(&eco, &reloaded) == 0);
    assert(reloaded == 1);
    assert(eco.model_count == 17);

    const nya_model_cfg *tiny = nya_ecosystem_find_model(&eco, "tiny", NULL);
    assert(tiny != NULL);
    assert(tiny->stream == 0);
    assert(tiny->tools == 0);
    assert(strcmp(tiny->chat_url, "https://override.example/v1/chat") == 0);

    nya_ecosystem_free(&eco);
    char cmd[600];
    snprintf(cmd, sizeof(cmd), "rm -rf %s", tmpdir);
    int rrc = system(cmd);
    (void)rrc;
}

static int deny_cb(const char *tool, const char *sum, void *ud) {
    (void)tool; (void)sum; (void)ud;
    return 0;
}

static void test_tools_safety_and_exec(void) {
    const char *tc_json =
        "[{\"id\":\"c1\",\"type\":\"function\",\"function\":"
        "{\"name\":\"list_dir\",\"arguments\":\"{\\\"path\\\":\\\".\\\"}\"}},"
        "{\"id\":\"c2\",\"type\":\"function\",\"function\":"
        "{\"name\":\"read_file\",\"arguments\":\"{\\\"path\\\":\\\"../etc/passwd\\\"}\"}},"
        "{\"id\":\"c3\",\"type\":\"function\",\"function\":"
        "{\"name\":\"write_file\",\"arguments\":\"{\\\"path\\\":\\\"foo.txt\\\",\\\"content\\\":\\\"x\\\"}\"}},"
        "{\"id\":\"c4\",\"type\":\"function\",\"function\":"
        "{\"name\":\"run_shell\",\"arguments\":\"{\\\"command\\\":\\\"rm -rf /\\\"}\"}}]";

    nya_tool_call *calls = NULL;
    size_t n = 0;
    assert(nya_tools_parse_calls(tc_json, &calls, &n) == 0);
    assert(n == 4);

    char *out = NULL;
    int denied = 0;
    assert(nya_tools_execute(&calls[0], 0, deny_cb, NULL, &out, &denied) == 0);
    assert(denied == 0 && strstr(out, "Makefile") != NULL);
    free(out);

    assert(nya_tools_execute(&calls[1], 0, deny_cb, NULL, &out, &denied) == 0);
    assert(strstr(out, "error:") != NULL);
    free(out);

    assert(nya_tools_execute(&calls[2], 0, deny_cb, NULL, &out, &denied) == 0);
    assert(denied == 1 && strcmp(out, "denied by user") == 0);
    free(out);

    assert(nya_tools_execute(&calls[3], 1, deny_cb, NULL, &out, &denied) == 0);
    assert(strstr(out, "blocked destructive") != NULL);
    free(out);

    nya_tools_free_calls(calls, n);
}

static int sse_cancel_check(void *ud) {
    int *flag = (int *)ud;
    assert(*flag == 0xCAFE);
    return 0;
}

static void sse_delta_check(nya_delta_kind kind, const char *text, void *ud) {
    int *saw = (int *)ud;
    if (kind == NYA_DELTA_REASONING && strstr(text, "think")) *saw |= 1;
    if (kind == NYA_DELTA_CONTENT && strstr(text, "meow")) *saw |= 2;
}

static void test_sse_streaming_and_per_model_overrides(void) {
    char tmpdir[] = "/tmp/nyaswarm_sse_XXXXXX";
    assert(mkdtemp(tmpdir) != NULL);

    char mock_curl[512];
    snprintf(mock_curl, sizeof(mock_curl), "%s/curl", tmpdir);
    FILE *f = fopen(mock_curl, "w");
    assert(f != NULL);
    fprintf(f,
            "#!/bin/sh\n"
            "BODY=$(cat)\n"
            "case \"$BODY\" in\n"
            "  *'\"stream\":false'*)\n"
            "    case \"$BODY\" in\n"
            "      *'\"tools\":'* ) echo '{\"error\":{\"message\":\"tools should be omitted\"}}'; printf '\\n__NYA_HTTP_CODE__:400\\n'; exit 0 ;;\n"
            "    esac\n"
            "    echo '{\"choices\":[{\"message\":{\"content\":\"nonstream-ok\"}}]}'\n"
            "    printf '\\n__NYA_HTTP_CODE__:200\\n'\n"
            "    ;;\n"
            "  *)\n"
            "    printf 'data: {\"choices\":[{\"delta\":{\"reasoning\":\"think\"}}]}\\n\\n'\n"
            "    printf 'data: {\"choices\":[{\"delta\":{\"content\":\"meow\"}}]}\\n\\n'\n"
            "    printf 'data: [DONE]\\n\\n'\n"
            "    printf '\\n__NYA_HTTP_CODE__:200\\n'\n"
            "    ;;\n"
            "esac\n");
    fclose(f);
    char chmod_cmd[600];
    snprintf(chmod_cmd, sizeof(chmod_cmd), "chmod +x %s", mock_curl);
    assert(system(chmod_cmd) == 0);

    const char *old_path = getenv("PATH");
    char new_path[2048];
    snprintf(new_path, sizeof(new_path), "%s:%s", tmpdir, old_path ? old_path : "/usr/bin:/bin");
    setenv("PATH", new_path, 1);
    setenv("GROQ_API_KEY", "test_key", 1);

    nya_ecosystem eco;
    nya_ecosystem_init(&eco, tmpdir);
    assert(nya_ecosystem_load(&eco, tmpdir) == 0);

    /* Add a model under groq with stream=false, tools=false */
    nya_model_cfg m_no = {0};
    snprintf(m_no.provider_id, sizeof(m_no.provider_id), "groq");
    snprintf(m_no.id, sizeof(m_no.id), "nostream-notools");
    m_no.stream = 0;
    m_no.tools = 0;
    m_no.reasoning = 0;
    assert(nya_ecosystem_save_model(&eco, &m_no, NULL) == 0);

    nya_session s;
    nya_session_init(&s, tmpdir);
    assert(nya_session_new(&s, tmpdir, "sse1", "groq", "qwen/qwen3.8-27b", "sys") == 0);
    nya_msg u = {0};
    u.role = NYA_ROLE_USER;
    u.content = "hi";
    assert(nya_session_add_msg(&s, &u) == 0);

    struct { int magic; int saw; } ud_pair = { 0xCAFE, 0 };
    nya_chat_opts opts = {
        .stream = 1,
        .reasoning = 1,
        .tools_enabled = 1,
        .temperature = 0.5,
        .max_tokens = 64,
        .tools_schema_json = nya_tools_schema_json(),
        .on_delta = NULL,
        .on_cancel_poll = sse_cancel_check,
        .userdata = &ud_pair.magic
    };
    nya_chat_response resp;
    assert(nya_provider_chat(&eco, "groq", "qwen/qwen3.8-27b", &s, &opts, &resp) == 0);
    assert(resp.content && strcmp(resp.content, "meow") == 0);
    assert(resp.reasoning && strcmp(resp.reasoning, "think") == 0);
    nya_chat_response_free(&resp);

    opts.on_cancel_poll = NULL;
    opts.on_delta = sse_delta_check;
    opts.userdata = &ud_pair.saw;
    assert(nya_provider_chat(&eco, "groq", "qwen/qwen3.8-27b", &s, &opts, &resp) == 0);
    assert(ud_pair.saw == 3);
    nya_chat_response_free(&resp);

    /* Verify nostream-notools model automatically disables stream & tools */
    assert(nya_provider_chat(&eco, "groq", "nostream-notools", &s, &opts, &resp) == 0);
    assert(resp.content && strcmp(resp.content, "nonstream-ok") == 0);
    nya_chat_response_free(&resp);

    nya_session_free(&s);
    nya_ecosystem_free(&eco);

    if (old_path) setenv("PATH", old_path, 1);
    char rm_cmd[600];
    snprintf(rm_cmd, sizeof(rm_cmd), "rm -rf %s", tmpdir);
    int rrc = system(rm_cmd);
    (void)rrc;
}

int main(void) {
    printf("nyaswarm unit tests:\n");
    RUN_TEST(test_buf_and_base64);
    RUN_TEST(test_json_parse_and_stringify);
    RUN_TEST(test_store_roundtrip_switch_fork_rewind);
    RUN_TEST(test_ecosystem_defaults_and_hot_reload);
    RUN_TEST(test_tools_safety_and_exec);
    RUN_TEST(test_sse_streaming_and_per_model_overrides);
    printf("All %d test suites passed!\n", tests_run);
    return 0;
}
