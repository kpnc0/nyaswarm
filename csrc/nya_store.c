#define _POSIX_C_SOURCE 200809L
#include "nya_store.h"
#include "nya_json.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

const char *nya_role_str(nya_role r) {
    switch (r) {
        case NYA_ROLE_SYSTEM: return "system";
        case NYA_ROLE_USER: return "user";
        case NYA_ROLE_ASSISTANT: return "assistant";
        case NYA_ROLE_TOOL: return "tool";
    }
    return "user";
}

nya_role nya_role_from_str(const char *s) {
    if (!s) return NYA_ROLE_USER;
    if (strcmp(s, "system") == 0) return NYA_ROLE_SYSTEM;
    if (strcmp(s, "assistant") == 0) return NYA_ROLE_ASSISTANT;
    if (strcmp(s, "tool") == 0) return NYA_ROLE_TOOL;
    return NYA_ROLE_USER;
}

void nya_msg_free_fields(nya_msg *m) {
    if (!m) return;
    free(m->provider);
    free(m->model);
    free(m->content);
    free(m->reasoning);
    free(m->reasoning_raw_json);
    free(m->image_path);
    free(m->image_mime);
    free(m->tool_calls_json);
    free(m->tool_call_id);
    free(m->tool_name);
    memset(m, 0, sizeof(*m));
}

static int copy_msg(nya_msg *dst, const nya_msg *src) {
    memset(dst, 0, sizeof(*dst));
    dst->id = src->id;
    snprintf(dst->timestamp, sizeof(dst->timestamp), "%s", src->timestamp);
    dst->role = src->role;
    if (src->provider) dst->provider = nya_strdup(src->provider);
    if (src->model) dst->model = nya_strdup(src->model);
    if (src->content) dst->content = nya_strdup(src->content);
    if (src->reasoning) dst->reasoning = nya_strdup(src->reasoning);
    if (src->reasoning_raw_json) dst->reasoning_raw_json = nya_strdup(src->reasoning_raw_json);
    if (src->image_path) dst->image_path = nya_strdup(src->image_path);
    if (src->image_mime) dst->image_mime = nya_strdup(src->image_mime);
    if (src->tool_calls_json) dst->tool_calls_json = nya_strdup(src->tool_calls_json);
    if (src->tool_call_id) dst->tool_call_id = nya_strdup(src->tool_call_id);
    if (src->tool_name) dst->tool_name = nya_strdup(src->tool_name);
    dst->prompt_tokens = src->prompt_tokens;
    dst->completion_tokens = src->completion_tokens;
    dst->latency_ms = src->latency_ms;
    return 0;
}

static void refresh_file_bytes(nya_session *s) {
    struct stat st;
    if (s->jsonl_path[0] && stat(s->jsonl_path, &st) == 0) {
        s->file_bytes = (size_t)st.st_size;
    } else {
        s->file_bytes = 0;
    }
}

static int append_jsonl_line(nya_session *s, const char *line, size_t len) {
    FILE *f = fopen(s->jsonl_path, "ab");
    if (!f) return -1;
    if (fwrite(line, 1, len, f) != len || fputc('\n', f) == EOF) {
        fclose(f);
        return -1;
    }
    fflush(f);
    fsync(fileno(f));
    fclose(f);
    refresh_file_bytes(s);
    return 0;
}

static void serialize_meta_line(const nya_session *s, nya_buf *out) {
    char ts[32];
    nya_now_iso(ts, sizeof(ts));
    nya_buf_append_str(out, "{\"type\":\"meta\",\"timestamp\":");
    nya_buf_append_json_str(out, ts);
    nya_buf_append_str(out, ",\"session_id\":");
    nya_buf_append_json_str(out, s->session_id);
    nya_buf_append_str(out, ",\"provider\":");
    nya_buf_append_json_str(out, s->active_provider);
    nya_buf_append_str(out, ",\"model\":");
    nya_buf_append_json_str(out, s->active_model);
    if (s->system_prompt && s->system_prompt[0]) {
        nya_buf_append_str(out, ",\"system_prompt\":");
        nya_buf_append_json_str(out, s->system_prompt);
    }
    nya_buf_append_char(out, '}');
}

static void serialize_msg_line(const nya_msg *m, nya_buf *out) {
    nya_buf_appendf(out, "{\"type\":\"message\",\"id\":%d,\"timestamp\":", m->id);
    nya_buf_append_json_str(out, m->timestamp);
    nya_buf_append_str(out, ",\"role\":");
    nya_buf_append_json_str(out, nya_role_str(m->role));
    if (m->provider && m->provider[0]) {
        nya_buf_append_str(out, ",\"provider\":");
        nya_buf_append_json_str(out, m->provider);
    }
    if (m->model && m->model[0]) {
        nya_buf_append_str(out, ",\"model\":");
        nya_buf_append_json_str(out, m->model);
    }
    nya_buf_append_str(out, ",\"content\":");
    nya_buf_append_json_str(out, m->content ? m->content : "");
    if (m->reasoning && m->reasoning[0]) {
        nya_buf_append_str(out, ",\"reasoning\":");
        nya_buf_append_json_str(out, m->reasoning);
    }
    if (m->reasoning_raw_json && m->reasoning_raw_json[0]) {
        nya_buf_appendf(out, ",\"reasoning_raw\":%s", m->reasoning_raw_json);
    }
    if (m->image_path && m->image_path[0]) {
        nya_buf_append_str(out, ",\"image_path\":");
        nya_buf_append_json_str(out, m->image_path);
    }
    if (m->image_mime && m->image_mime[0]) {
        nya_buf_append_str(out, ",\"image_mime\":");
        nya_buf_append_json_str(out, m->image_mime);
    }
    if (m->tool_calls_json && m->tool_calls_json[0]) {
        nya_buf_appendf(out, ",\"tool_calls\":%s", m->tool_calls_json);
    }
    if (m->tool_call_id && m->tool_call_id[0]) {
        nya_buf_append_str(out, ",\"tool_call_id\":");
        nya_buf_append_json_str(out, m->tool_call_id);
    }
    if (m->tool_name && m->tool_name[0]) {
        nya_buf_append_str(out, ",\"tool_name\":");
        nya_buf_append_json_str(out, m->tool_name);
    }
    if (m->prompt_tokens > 0 || m->completion_tokens > 0) {
        nya_buf_appendf(out, ",\"prompt_tokens\":%d,\"completion_tokens\":%d",
                        m->prompt_tokens, m->completion_tokens);
    }
    if (m->latency_ms > 0) {
        nya_buf_appendf(out, ",\"latency_ms\":%lld", (long long)m->latency_ms);
    }
    nya_buf_append_char(out, '}');
}

static int push_msg_mem(nya_session *s, const nya_msg *m) {
    if (s->msg_count == s->msg_cap) {
        size_t nc = s->msg_cap ? s->msg_cap * 2 : 16;
        nya_msg *nm = realloc(s->msgs, nc * sizeof(nya_msg));
        if (!nm) return -1;
        s->msgs = nm;
        s->msg_cap = nc;
    }
    copy_msg(&s->msgs[s->msg_count], m);
    s->msg_count++;
    return 0;
}

void nya_session_init(nya_session *s, const char *base_dir) {
    memset(s, 0, sizeof(*s));
    snprintf(s->dir_path, sizeof(s->dir_path), "%s/sessions",
             (base_dir && base_dir[0]) ? base_dir : ".nyaswarm");
}

void nya_session_free(nya_session *s) {
    if (!s) return;
    free(s->system_prompt);
    for (size_t i = 0; i < s->msg_count; i++) {
        nya_msg_free_fields(&s->msgs[i]);
    }
    free(s->msgs);
    memset(s, 0, sizeof(*s));
}

int nya_session_new(nya_session *s, const char *base_dir, const char *session_id,
                    const char *provider, const char *model, const char *system_prompt) {
    nya_session_free(s);
    nya_session_init(s, base_dir);
    if (nya_ensure_dir(s->dir_path) != 0) return -1;

    if (session_id && session_id[0]) {
        snprintf(s->session_id, sizeof(s->session_id), "%s", session_id);
    } else {
        char stamp[32];
        nya_now_stamp(stamp, sizeof(stamp));
        snprintf(s->session_id, sizeof(s->session_id), "%s", stamp);
    }
    snprintf(s->jsonl_path, sizeof(s->jsonl_path), "%s/%s.jsonl", s->dir_path, s->session_id);
    snprintf(s->md_path, sizeof(s->md_path), "%s/%s.md", s->dir_path, s->session_id);

    /* Ensure unique filename if called multiple times in the same second */
    if (!session_id || !session_id[0]) {
        struct stat st;
        int suffix = 1;
        while (stat(s->jsonl_path, &st) == 0 && suffix < 100) {
            char stamp[32];
            nya_now_stamp(stamp, sizeof(stamp));
            snprintf(s->session_id, sizeof(s->session_id), "%s-%d", stamp, suffix++);
            snprintf(s->jsonl_path, sizeof(s->jsonl_path), "%s/%s.jsonl", s->dir_path, s->session_id);
            snprintf(s->md_path, sizeof(s->md_path), "%s/%s.md", s->dir_path, s->session_id);
        }
    }

    snprintf(s->active_provider, sizeof(s->active_provider), "%s",
             provider ? provider : "openrouter");
    snprintf(s->active_model, sizeof(s->active_model), "%s",
             model ? model : "deepseek/deepseek-v4.1-flash-1017");
    if (system_prompt && system_prompt[0]) {
        s->system_prompt = nya_strdup(system_prompt);
    }

    nya_buf line;
    nya_buf_init(&line);
    serialize_meta_line(s, &line);
    int rc = nya_write_file_atomic(s->jsonl_path, line.data, line.len);
    nya_buf_free(&line);
    if (rc == 0) {
        FILE *f = fopen(s->jsonl_path, "ab");
        if (f) {
            fputc('\n', f);
            fclose(f);
        }
        refresh_file_bytes(s);
    }
    return rc;
}

static int parse_session_line(nya_session *s, const char *line) {
    char err[128];
    nya_json_val *v = nya_json_parse(line, err, sizeof(err));
    if (!v) return -1;
    const char *type = nya_json_get_str(v, "type");
    if (!type) {
        nya_json_free(v);
        return 0;
    }
    if (strcmp(type, "meta") == 0) {
        const char *sid = nya_json_get_str(v, "session_id");
        const char *prov = nya_json_get_str(v, "provider");
        const char *mod = nya_json_get_str(v, "model");
        const char *sys = nya_json_get_str(v, "system_prompt");
        if (sid) snprintf(s->session_id, sizeof(s->session_id), "%s", sid);
        if (prov) snprintf(s->active_provider, sizeof(s->active_provider), "%s", prov);
        if (mod) snprintf(s->active_model, sizeof(s->active_model), "%s", mod);
        if (sys) {
            free(s->system_prompt);
            s->system_prompt = nya_strdup(sys);
        }
    } else if (strcmp(type, "switch") == 0) {
        const char *prov = nya_json_get_str(v, "to_provider");
        const char *mod = nya_json_get_str(v, "to_model");
        if (prov) snprintf(s->active_provider, sizeof(s->active_provider), "%s", prov);
        if (mod) snprintf(s->active_model, sizeof(s->active_model), "%s", mod);
    } else if (strcmp(type, "message") == 0) {
        nya_msg m;
        memset(&m, 0, sizeof(m));
        m.id = (int)nya_json_get_num(v, "id", (double)(s->msg_count + 1));
        const char *ts = nya_json_get_str(v, "timestamp");
        if (ts) snprintf(m.timestamp, sizeof(m.timestamp), "%s", ts);
        m.role = nya_role_from_str(nya_json_get_str(v, "role"));
        const char *prov = nya_json_get_str(v, "provider");
        const char *mod = nya_json_get_str(v, "model");
        const char *content = nya_json_get_str(v, "content");
        const char *reasoning = nya_json_get_str(v, "reasoning");
        const char *img_p = nya_json_get_str(v, "image_path");
        const char *img_m = nya_json_get_str(v, "image_mime");
        const char *tc_id = nya_json_get_str(v, "tool_call_id");
        const char *t_name = nya_json_get_str(v, "tool_name");
        if (prov) m.provider = nya_strdup(prov);
        if (mod) m.model = nya_strdup(mod);
        if (content) m.content = nya_strdup(content);
        if (reasoning) m.reasoning = nya_strdup(reasoning);
        if (img_p) m.image_path = nya_strdup(img_p);
        if (img_m) m.image_mime = nya_strdup(img_m);
        if (tc_id) m.tool_call_id = nya_strdup(tc_id);
        if (t_name) m.tool_name = nya_strdup(t_name);

        const nya_json_val *rr = nya_json_get(v, "reasoning_raw");
        if (rr) {
            nya_buf jb;
            nya_buf_init(&jb);
            if (nya_json_stringify(rr, &jb, 0, 0) == 0) {
                m.reasoning_raw_json = nya_buf_detach(&jb, NULL);
            } else {
                nya_buf_free(&jb);
            }
        }
        const nya_json_val *tc = nya_json_get(v, "tool_calls");
        if (tc) {
            nya_buf tb;
            nya_buf_init(&tb);
            if (nya_json_stringify(tc, &tb, 0, 0) == 0) {
                m.tool_calls_json = nya_buf_detach(&tb, NULL);
            } else {
                nya_buf_free(&tb);
            }
        }
        m.prompt_tokens = (int)nya_json_get_num(v, "prompt_tokens", 0);
        m.completion_tokens = (int)nya_json_get_num(v, "completion_tokens", 0);
        m.latency_ms = (int64_t)nya_json_get_num(v, "latency_ms", 0);
        push_msg_mem(s, &m);
        nya_msg_free_fields(&m);
    }
    nya_json_free(v);
    return 0;
}

int nya_session_load(nya_session *s, const char *base_dir, const char *id_or_path) {
    if (!id_or_path || !id_or_path[0]) return -1;
    nya_session_free(s);
    nya_session_init(s, base_dir);

    if (strchr(id_or_path, '/') || strstr(id_or_path, ".jsonl")) {
        snprintf(s->jsonl_path, sizeof(s->jsonl_path), "%s", id_or_path);
        const char *slash = strrchr(id_or_path, '/');
        const char *base = slash ? slash + 1 : id_or_path;
        snprintf(s->session_id, sizeof(s->session_id), "%s", base);
        char *dot = strstr(s->session_id, ".jsonl");
        if (dot) *dot = '\0';
    } else {
        snprintf(s->session_id, sizeof(s->session_id), "%s", id_or_path);
        snprintf(s->jsonl_path, sizeof(s->jsonl_path), "%s/%s.jsonl", s->dir_path, s->session_id);
    }
    snprintf(s->md_path, sizeof(s->md_path), "%s/%s.md", s->dir_path, s->session_id);

    char *raw = NULL;
    size_t len = 0;
    if (nya_load_file(s->jsonl_path, &raw, &len) != 0) return -1;

    char *p = raw;
    while (*p) {
        char *nl = strchr(p, '\n');
        if (nl) *nl = '\0';
        size_t l = strlen(p);
        if (l > 0 && p[l - 1] == '\r') p[--l] = '\0';
        if (l > 0) parse_session_line(s, p);
        if (!nl) break;
        p = nl + 1;
    }
    free(raw);
    refresh_file_bytes(s);
    return 0;
}

int nya_session_add_msg(nya_session *s, const nya_msg *msg) {
    if (!s || !msg) return -1;
    nya_msg copy;
    copy_msg(&copy, msg);
    copy.id = (int)s->msg_count + 1;
    if (!copy.timestamp[0]) nya_now_iso(copy.timestamp, sizeof(copy.timestamp));
    if (push_msg_mem(s, &copy) != 0) {
        nya_msg_free_fields(&copy);
        return -1;
    }
    nya_buf line;
    nya_buf_init(&line);
    serialize_msg_line(&copy, &line);
    int rc = append_jsonl_line(s, line.data, line.len);
    nya_buf_free(&line);
    nya_msg_free_fields(&copy);
    return rc;
}

int nya_session_record_switch(nya_session *s, const char *new_provider, const char *new_model) {
    if (!s || !new_provider || !new_model) return -1;
    char ts[32];
    nya_now_iso(ts, sizeof(ts));
    nya_buf line;
    nya_buf_init(&line);
    nya_buf_append_str(&line, "{\"type\":\"switch\",\"timestamp\":");
    nya_buf_append_json_str(&line, ts);
    nya_buf_append_str(&line, ",\"from_provider\":");
    nya_buf_append_json_str(&line, s->active_provider);
    nya_buf_append_str(&line, ",\"from_model\":");
    nya_buf_append_json_str(&line, s->active_model);
    nya_buf_append_str(&line, ",\"to_provider\":");
    nya_buf_append_json_str(&line, new_provider);
    nya_buf_append_str(&line, ",\"to_model\":");
    nya_buf_append_json_str(&line, new_model);
    nya_buf_append_char(&line, '}');

    snprintf(s->active_provider, sizeof(s->active_provider), "%s", new_provider);
    snprintf(s->active_model, sizeof(s->active_model), "%s", new_model);

    int rc = append_jsonl_line(s, line.data, line.len);
    nya_buf_free(&line);
    return rc;
}

static int rewrite_full_session(nya_session *s) {
    nya_buf all;
    nya_buf_init(&all);
    serialize_meta_line(s, &all);
    nya_buf_append_char(&all, '\n');
    for (size_t i = 0; i < s->msg_count; i++) {
        s->msgs[i].id = (int)i + 1;
        serialize_msg_line(&s->msgs[i], &all);
        nya_buf_append_char(&all, '\n');
    }
    int rc = nya_write_file_atomic(s->jsonl_path, all.data, all.len);
    nya_buf_free(&all);
    refresh_file_bytes(s);
    return rc;
}

int nya_session_set_system_prompt(nya_session *s, const char *system_prompt) {
    if (!s) return -1;
    free(s->system_prompt);
    s->system_prompt = (system_prompt && system_prompt[0]) ? nya_strdup(system_prompt) : NULL;
    return rewrite_full_session(s);
}

int nya_session_rewind(nya_session *s, size_t keep_count) {
    if (!s || keep_count > s->msg_count) return -1;
    for (size_t i = keep_count; i < s->msg_count; i++) {
        nya_msg_free_fields(&s->msgs[i]);
    }
    s->msg_count = keep_count;
    return rewrite_full_session(s);
}

int nya_session_fork(const nya_session *src, nya_session *dst, const char *new_id) {
    if (!src || !dst) return -1;
    const char *slash = strrchr(src->dir_path, '/');
    char base[512];
    if (slash) {
        size_t n = (size_t)(slash - src->dir_path);
        if (n >= sizeof(base)) n = sizeof(base) - 1;
        memcpy(base, src->dir_path, n);
        base[n] = '\0';
    } else {
        snprintf(base, sizeof(base), ".nyaswarm");
    }
    if (nya_session_new(dst, base, new_id, src->active_provider,
                        src->active_model, src->system_prompt) != 0) {
        return -1;
    }
    for (size_t i = 0; i < src->msg_count; i++) {
        if (nya_session_add_msg(dst, &src->msgs[i]) != 0) return -1;
    }
    return 0;
}

int nya_session_export_md(const nya_session *s, const char *out_path) {
    if (!s) return -1;
    const char *path = (out_path && out_path[0]) ? out_path : s->md_path;
    nya_buf md;
    nya_buf_init(&md);
    nya_buf_appendf(&md, "# nyaswarm Session `%s`\n\n", s->session_id);
    nya_buf_appendf(&md, "- **Active Provider**: `%s`\n", s->active_provider);
    nya_buf_appendf(&md, "- **Active Model**: `%s`\n", s->active_model);
    nya_buf_appendf(&md, "- **Source JSONL**: `%s`\n", s->jsonl_path);
    nya_buf_appendf(&md, "- **Messages**: %zu\n\n", s->msg_count);
    if (s->system_prompt && s->system_prompt[0]) {
        nya_buf_appendf(&md, "## System Prompt\n\n%s\n\n", s->system_prompt);
    }
    nya_buf_append_str(&md, "---\n\n");
    for (size_t i = 0; i < s->msg_count; i++) {
        const nya_msg *m = &s->msgs[i];
        nya_buf_appendf(&md, "### #%d `%s`", m->id, nya_role_str(m->role));
        if (m->provider && m->model) {
            nya_buf_appendf(&md, " (%s / %s)", m->provider, m->model);
        }
        if (m->timestamp[0]) nya_buf_appendf(&md, " · %s", m->timestamp);
        nya_buf_append_str(&md, "\n\n");
        if (m->image_path && m->image_path[0]) {
            nya_buf_appendf(&md, "> Attached image: `%s` (%s)\n\n",
                            m->image_path, m->image_mime ? m->image_mime : "image");
        }
        if (m->reasoning && m->reasoning[0]) {
            nya_buf_append_str(&md, "<details><summary>Reasoning</summary>\n\n");
            nya_buf_append_str(&md, m->reasoning);
            nya_buf_append_str(&md, "\n\n</details>\n\n");
        }
        if (m->tool_calls_json && m->tool_calls_json[0]) {
            nya_buf_appendf(&md, "**Tool Calls:**\n```json\n%s\n```\n\n", m->tool_calls_json);
        }
        if (m->tool_name && m->tool_name[0]) {
            nya_buf_appendf(&md, "**Tool Result (`%s`):**\n\n", m->tool_name);
        }
        if (m->content && m->content[0]) {
            nya_buf_append_str(&md, m->content);
            nya_buf_append_str(&md, "\n\n");
        }
    }
    int rc = nya_write_file_atomic(path, md.data, md.len);
    nya_buf_free(&md);
    return rc;
}

static int cmp_session_desc(const void *a, const void *b) {
    const nya_session_info *sa = (const nya_session_info *)a;
    const nya_session_info *sb = (const nya_session_info *)b;
    return strcmp(sb->session_id, sa->session_id);
}

int nya_session_list(const char *base_dir, nya_session_info **out_list, size_t *out_count) {
    *out_list = NULL;
    *out_count = 0;
    char dir[512];
    snprintf(dir, sizeof(dir), "%s/sessions", (base_dir && base_dir[0]) ? base_dir : ".nyaswarm");
    DIR *d = opendir(dir);
    if (!d) return 0;

    nya_session_info *arr = NULL;
    size_t count = 0, cap = 0;
    struct dirent *ent;
    while ((ent = readdir(d)) != NULL) {
        size_t nlen = strlen(ent->d_name);
        if (nlen <= 6 || strcmp(ent->d_name + nlen - 6, ".jsonl") != 0) continue;
        if (count == cap) {
            size_t nc = cap ? cap * 2 : 16;
            nya_session_info *na = realloc(arr, nc * sizeof(nya_session_info));
            if (!na) break;
            arr = na;
            cap = nc;
        }
        nya_session_info *info = &arr[count];
        memset(info, 0, sizeof(*info));
        size_t id_len = nlen - 6;
        if (id_len >= sizeof(info->session_id)) id_len = sizeof(info->session_id) - 1;
        memcpy(info->session_id, ent->d_name, id_len);
        snprintf(info->jsonl_path, sizeof(info->jsonl_path), "%s/%s", dir, ent->d_name);

        nya_session tmp;
        nya_session_init(&tmp, base_dir);
        if (nya_session_load(&tmp, base_dir, info->jsonl_path) == 0) {
            snprintf(info->last_provider, sizeof(info->last_provider), "%s", tmp.active_provider);
            snprintf(info->last_model, sizeof(info->last_model), "%s", tmp.active_model);
            info->msg_count = tmp.msg_count;
            info->file_bytes = tmp.file_bytes;
            for (size_t i = 0; i < tmp.msg_count; i++) {
                if (tmp.msgs[i].timestamp[0]) {
                    snprintf(info->updated_at, sizeof(info->updated_at), "%s", tmp.msgs[i].timestamp);
                }
                if (!info->preview[0] && tmp.msgs[i].role == NYA_ROLE_USER && tmp.msgs[i].content) {
                    snprintf(info->preview, sizeof(info->preview), "%s", tmp.msgs[i].content);
                    for (char *q = info->preview; *q; q++) {
                        if (*q == '\n' || *q == '\r') *q = ' ';
                    }
                }
            }
        }
        nya_session_free(&tmp);
        count++;
    }
    closedir(d);
    if (count > 1) qsort(arr, count, sizeof(nya_session_info), cmp_session_desc);
    *out_list = arr;
    *out_count = count;
    return 0;
}

void nya_session_list_free(nya_session_info *list) {
    free(list);
}
