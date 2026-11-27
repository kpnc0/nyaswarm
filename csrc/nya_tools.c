#define _POSIX_C_SOURCE 200809L
#include "nya_tools.h"
#include "nya_json.h"

#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

static const char TOOLS_SCHEMA[] =
    "["
    "{\"type\":\"function\",\"function\":{"
    "\"name\":\"list_dir\","
    "\"description\":\"List files and subdirectories in a workspace directory.\","
    "\"parameters\":{\"type\":\"object\",\"properties\":{"
    "\"path\":{\"type\":\"string\",\"description\":\"Relative directory path (default '.')\"}"
    "},\"required\":[]}"
    "}},"
    "{\"type\":\"function\",\"function\":{"
    "\"name\":\"read_file\","
    "\"description\":\"Read lines from a text file in the workspace.\","
    "\"parameters\":{\"type\":\"object\",\"properties\":{"
    "\"path\":{\"type\":\"string\",\"description\":\"File path to read\"},"
    "\"start_line\":{\"type\":\"integer\",\"description\":\"1-based start line (default 1)\"},"
    "\"end_line\":{\"type\":\"integer\",\"description\":\"1-based end line inclusive (default 160)\"}"
    "},\"required\":[\"path\"]}"
    "}},"
    "{\"type\":\"function\",\"function\":{"
    "\"name\":\"search_text\","
    "\"description\":\"Search for a substring across workspace files.\","
    "\"parameters\":{\"type\":\"object\",\"properties\":{"
    "\"pattern\":{\"type\":\"string\",\"description\":\"Substring to search for\"},"
    "\"path\":{\"type\":\"string\",\"description\":\"Subdirectory to search (default '.')\"}"
    "},\"required\":[\"pattern\"]}"
    "}},"
    "{\"type\":\"function\",\"function\":{"
    "\"name\":\"write_file\","
    "\"description\":\"Create or overwrite a file in the workspace.\","
    "\"parameters\":{\"type\":\"object\",\"properties\":{"
    "\"path\":{\"type\":\"string\",\"description\":\"Target file path\"},"
    "\"content\":{\"type\":\"string\",\"description\":\"Full file contents\"}"
    "},\"required\":[\"path\",\"content\"]}"
    "}},"
    "{\"type\":\"function\",\"function\":{"
    "\"name\":\"run_shell\","
    "\"description\":\"Run a shell command in the workspace directory.\","
    "\"parameters\":{\"type\":\"object\",\"properties\":{"
    "\"command\":{\"type\":\"string\",\"description\":\"Shell command to execute\"}"
    "},\"required\":[\"command\"]}"
    "}}"
    "]";

const char *nya_tools_schema_json(void) {
    return TOOLS_SCHEMA;
}

int nya_tool_is_mutative(const char *tool_name) {
    if (!tool_name) return 1;
    return (strcmp(tool_name, "write_file") == 0 || strcmp(tool_name, "run_shell") == 0);
}

static int path_is_safe_rel(const char *path) {
    if (!path || !path[0]) return 0;
    if (path[0] == '/') return 0;
    if (strcmp(path, "..") == 0) return 0;
    if (strncmp(path, "../", 3) == 0) return 0;
    if (strstr(path, "/../") != NULL) return 0;
    size_t n = strlen(path);
    if (n >= 3 && strcmp(path + n - 3, "/..") == 0) return 0;
    return 1;
}

static int is_destructive_cmd(const char *cmd) {
    if (!cmd) return 1;
    if (strstr(cmd, "rm -rf /") || strstr(cmd, "rm -fr /") ||
        strstr(cmd, "mkfs") || strstr(cmd, "dd if=") ||
        strstr(cmd, ":(){ :|:& };:")) {
        return 1;
    }
    return 0;
}

int nya_tools_parse_calls(const char *tool_calls_json, nya_tool_call **out_calls,
                          size_t *out_count) {
    *out_calls = NULL;
    *out_count = 0;
    if (!tool_calls_json || !tool_calls_json[0]) return 0;
    char err[128];
    nya_json_val *arr = nya_json_parse(tool_calls_json, err, sizeof(err));
    if (!arr || arr->type != NYA_JSON_ARRAY) {
        nya_json_free(arr);
        return -1;
    }
    size_t n = nya_json_arr_len(arr);
    if (n == 0) {
        nya_json_free(arr);
        return 0;
    }
    nya_tool_call *calls = calloc(n, sizeof(nya_tool_call));
    if (!calls) {
        nya_json_free(arr);
        return -1;
    }
    size_t valid = 0;
    for (size_t i = 0; i < n; i++) {
        const nya_json_val *item = nya_json_arr_get(arr, i);
        const char *id = nya_json_get_str(item, "id");
        const nya_json_val *fn = nya_json_get(item, "function");
        const char *name = fn ? nya_json_get_str(fn, "name") : NULL;
        const char *args = fn ? nya_json_get_str(fn, "arguments") : NULL;
        if (!name || !name[0]) continue;
        calls[valid].id = nya_strdup(id ? id : "call_0");
        calls[valid].name = nya_strdup(name);
        calls[valid].arguments_json = nya_strdup(args ? args : "{}");
        valid++;
    }
    nya_json_free(arr);
    *out_calls = calls;
    *out_count = valid;
    return 0;
}

void nya_tools_free_calls(nya_tool_call *calls, size_t count) {
    if (!calls) return;
    for (size_t i = 0; i < count; i++) {
        free(calls[i].id);
        free(calls[i].name);
        free(calls[i].arguments_json);
    }
    free(calls);
}

static char *exec_list_dir(const char *path) {
    const char *target = (path && path[0]) ? path : ".";
    if (!path_is_safe_rel(target)) return nya_strdup("error: path must be relative inside workspace");
    DIR *d = opendir(target);
    if (!d) {
        nya_buf b;
        nya_buf_init(&b);
        nya_buf_appendf(&b, "error: cannot open '%s': %s", target, strerror(errno));
        return nya_buf_detach(&b, NULL);
    }
    nya_buf out;
    nya_buf_init(&out);
    struct dirent *ent;
    int count = 0;
    while ((ent = readdir(d)) != NULL) {
        if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) continue;
        if (count >= 200) {
            nya_buf_append_str(&out, "... (truncated at 200 entries)\n");
            break;
        }
        char full[1024];
        snprintf(full, sizeof(full), "%s/%s", target, ent->d_name);
        struct stat st;
        if (stat(full, &st) == 0 && S_ISDIR(st.st_mode)) {
            nya_buf_appendf(&out, "%s/\n", ent->d_name);
        } else if (stat(full, &st) == 0) {
            nya_buf_appendf(&out, "%s (%lld bytes)\n", ent->d_name, (long long)st.st_size);
        } else {
            nya_buf_appendf(&out, "%s\n", ent->d_name);
        }
        count++;
    }
    closedir(d);
    if (out.len == 0) nya_buf_append_str(&out, "(empty directory)");
    return nya_buf_detach(&out, NULL);
}

static char *exec_read_file(const char *path, int start_line, int end_line) {
    if (!path_is_safe_rel(path)) return nya_strdup("error: path must be relative inside workspace");
    FILE *f = fopen(path, "rb");
    if (!f) {
        nya_buf b;
        nya_buf_init(&b);
        nya_buf_appendf(&b, "error: cannot read '%s': %s", path, strerror(errno));
        return nya_buf_detach(&b, NULL);
    }
    if (start_line < 1) start_line = 1;
    if (end_line < start_line) end_line = start_line + 159;
    if (end_line - start_line > 300) end_line = start_line + 300;

    nya_buf out;
    nya_buf_init(&out);
    char line[4096];
    int lineno = 0;
    while (fgets(line, sizeof(line), f)) {
        lineno++;
        if (lineno < start_line) continue;
        if (lineno > end_line) break;
        nya_buf_appendf(&out, "%d: %s", lineno, line);
        if (out.len > 16384) {
            nya_buf_append_str(&out, "\n... (output truncated at 16 KB)\n");
            break;
        }
    }
    fclose(f);
    if (out.len == 0) nya_buf_append_str(&out, "(no lines in requested range)");
    return nya_buf_detach(&out, NULL);
}

static void search_walk(const char *dir, const char *pattern, nya_buf *out, int *matches) {
    if (*matches >= 60 || out->len > 16384) return;
    DIR *d = opendir(dir);
    if (!d) return;
    struct dirent *ent;
    while ((ent = readdir(d)) != NULL && *matches < 60 && out->len <= 16384) {
        if (ent->d_name[0] == '.' &&
            (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0 ||
             strcmp(ent->d_name, ".git") == 0 || strcmp(ent->d_name, ".venv") == 0 ||
             strcmp(ent->d_name, ".nyaswarm") == 0)) {
            continue;
        }
        if (strcmp(ent->d_name, "build") == 0) continue;

        char full[1024];
        if (strcmp(dir, ".") == 0) snprintf(full, sizeof(full), "%s", ent->d_name);
        else snprintf(full, sizeof(full), "%s/%s", dir, ent->d_name);

        struct stat st;
        if (lstat(full, &st) != 0 || S_ISLNK(st.st_mode)) continue;
        if (S_ISDIR(st.st_mode)) {
            search_walk(full, pattern, out, matches);
        } else if (S_ISREG(st.st_mode) && st.st_size < 1024 * 1024) {
            FILE *f = fopen(full, "rb");
            if (!f) continue;
            char line[2048];
            int lineno = 0;
            while (fgets(line, sizeof(line), f) && *matches < 60) {
                lineno++;
                if (strstr(line, pattern)) {
                    size_t l = strlen(line);
                    while (l > 0 && (line[l - 1] == '\n' || line[l - 1] == '\r')) line[--l] = '\0';
                    nya_buf_appendf(out, "%s:%d: %.180s\n", full, lineno, line);
                    (*matches)++;
                }
            }
            fclose(f);
        }
    }
    closedir(d);
}

static char *exec_search_text(const char *pattern, const char *path) {
    if (!pattern || !pattern[0]) return nya_strdup("error: pattern required");
    const char *target = (path && path[0]) ? path : ".";
    if (!path_is_safe_rel(target)) return nya_strdup("error: path must be relative inside workspace");
    nya_buf out;
    nya_buf_init(&out);
    int matches = 0;
    search_walk(target, pattern, &out, &matches);
    if (matches == 0) nya_buf_append_str(&out, "(no matches)");
    return nya_buf_detach(&out, NULL);
}

static char *exec_run_shell(const char *cmd) {
    if (is_destructive_cmd(cmd)) {
        return nya_strdup("error: blocked destructive shell command");
    }
    int pfd[2];
    if (pipe(pfd) != 0) return nya_strdup("error: pipe failed");
    pid_t pid = fork();
    if (pid < 0) {
        close(pfd[0]);
        close(pfd[1]);
        return nya_strdup("error: fork failed");
    }
    if (pid == 0) {
        dup2(pfd[1], STDOUT_FILENO);
        dup2(pfd[1], STDERR_FILENO);
        close(pfd[0]);
        close(pfd[1]);
        char *argv[] = {"sh", "-c", (char *)cmd, NULL};
        execvp("sh", argv);
        _exit(127);
    }
    close(pfd[1]);
    nya_buf out;
    nya_buf_init(&out);
    char tmp[2048];
    ssize_t r;
    while ((r = read(pfd[0], tmp, sizeof(tmp))) > 0) {
        if (out.len + (size_t)r > 16384) {
            size_t take = 16384 - out.len;
            if (take > 0) nya_buf_append(&out, tmp, take);
            nya_buf_append_str(&out, "\n... (output truncated at 16 KB)\n");
            break;
        }
        nya_buf_append(&out, tmp, (size_t)r);
    }
    close(pfd[0]);
    int status = 0;
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
    int code = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
    nya_buf_appendf(&out, "\n[exit code: %d]", code);
    return nya_buf_detach(&out, NULL);
}

int nya_tools_execute(const nya_tool_call *call, int auto_approve,
                      nya_tool_confirm_cb confirm_cb, void *userdata,
                      char **out_text, int *out_denied) {
    if (out_denied) *out_denied = 0;
    *out_text = NULL;
    char jerr[128];
    nya_json_val *args = nya_json_parse(call->arguments_json ? call->arguments_json : "{}",
                                        jerr, sizeof(jerr));
    if (!args) {
        *out_text = nya_strdup("error: invalid JSON tool arguments");
        return -1;
    }

    if (strcmp(call->name, "list_dir") == 0) {
        *out_text = exec_list_dir(nya_json_get_str(args, "path"));
    } else if (strcmp(call->name, "read_file") == 0) {
        const char *path = nya_json_get_str(args, "path");
        int s = (int)nya_json_get_num(args, "start_line", 1);
        int e = (int)nya_json_get_num(args, "end_line", s + 159);
        *out_text = exec_read_file(path, s, e);
    } else if (strcmp(call->name, "search_text") == 0) {
        const char *pat = nya_json_get_str(args, "pattern");
        const char *path = nya_json_get_str(args, "path");
        *out_text = exec_search_text(pat, path);
    } else if (strcmp(call->name, "write_file") == 0) {
        const char *path = nya_json_get_str(args, "path");
        const char *content = nya_json_get_str(args, "content");
        if (!path_is_safe_rel(path)) {
            *out_text = nya_strdup("error: path must be relative inside workspace");
        } else {
            int ok = auto_approve;
            if (!ok && confirm_cb) {
                char sum[256];
                snprintf(sum, sizeof(sum), "write_file -> %s (%zu bytes)",
                         path, content ? strlen(content) : 0);
                ok = confirm_cb("write_file", sum, userdata);
            }
            if (!ok) {
                if (out_denied) *out_denied = 1;
                *out_text = nya_strdup("denied by user");
            } else {
                const char *data = content ? content : "";
                if (nya_write_file_atomic(path, data, strlen(data)) == 0) {
                    nya_buf b;
                    nya_buf_init(&b);
                    nya_buf_appendf(&b, "wrote %zu bytes to %s", strlen(data), path);
                    *out_text = nya_buf_detach(&b, NULL);
                } else {
                    *out_text = nya_strdup("error: failed to write file");
                }
            }
        }
    } else if (strcmp(call->name, "run_shell") == 0) {
        const char *cmd = nya_json_get_str(args, "command");
        if (!cmd || !cmd[0]) {
            *out_text = nya_strdup("error: command required");
        } else if (is_destructive_cmd(cmd)) {
            *out_text = nya_strdup("error: blocked destructive shell command");
        } else {
            int ok = auto_approve;
            if (!ok && confirm_cb) {
                char sum[320];
                snprintf(sum, sizeof(sum), "run_shell: %.280s", cmd);
                ok = confirm_cb("run_shell", sum, userdata);
            }
            if (!ok) {
                if (out_denied) *out_denied = 1;
                *out_text = nya_strdup("denied by user");
            } else {
                *out_text = exec_run_shell(cmd);
            }
        }
    } else {
        nya_buf b;
        nya_buf_init(&b);
        nya_buf_appendf(&b, "error: unknown tool '%s'", call->name);
        *out_text = nya_buf_detach(&b, NULL);
    }

    nya_json_free(args);
    return 0;
}

int nya_agent_run_turn(const nya_ecosystem *eco, nya_session *session,
                       const char *provider_id, const char *model_id,
                       const nya_chat_opts *base_opts, int auto_approve,
                       nya_tool_confirm_cb confirm_cb, nya_tool_event_cb event_cb,
                       char *err_buf, size_t err_cap) {
    if (err_buf && err_cap) err_buf[0] = '\0';
    nya_chat_opts opts = *base_opts;
    opts.tools_schema_json = opts.tools_enabled ? nya_tools_schema_json() : NULL;

    for (int step = 0; step < 8; step++) {
        nya_chat_response resp;
        int rc = nya_provider_chat(eco, provider_id, model_id, session, &opts, &resp);
        if (rc != 0) {
            if (err_buf && err_cap) snprintf(err_buf, err_cap, "%s", resp.error);
            if (resp.cancelled && resp.content && resp.content[0]) {
                nya_msg partial;
                memset(&partial, 0, sizeof(partial));
                partial.role = NYA_ROLE_ASSISTANT;
                partial.provider = (char *)provider_id;
                partial.model = (char *)model_id;
                partial.content = resp.content;
                partial.reasoning = resp.reasoning;
                partial.latency_ms = resp.latency_ms;
                nya_session_add_msg(session, &partial);
            }
            nya_chat_response_free(&resp);
            return -1;
        }

        nya_msg amsg;
        memset(&amsg, 0, sizeof(amsg));
        amsg.role = NYA_ROLE_ASSISTANT;
        amsg.provider = (char *)provider_id;
        amsg.model = (char *)model_id;
        amsg.content = resp.content ? resp.content : "";
        amsg.reasoning = resp.reasoning;
        amsg.reasoning_raw_json = resp.reasoning_raw_json;
        amsg.tool_calls_json = resp.tool_calls_json;
        amsg.prompt_tokens = resp.prompt_tokens;
        amsg.completion_tokens = resp.completion_tokens;
        amsg.latency_ms = resp.latency_ms;
        nya_session_add_msg(session, &amsg);

        if (!resp.tool_calls_json || !resp.tool_calls_json[0] || !opts.tools_enabled) {
            nya_chat_response_free(&resp);
            return 0;
        }

        nya_tool_call *calls = NULL;
        size_t ncalls = 0;
        if (nya_tools_parse_calls(resp.tool_calls_json, &calls, &ncalls) != 0 || ncalls == 0) {
            nya_tools_free_calls(calls, ncalls);
            nya_chat_response_free(&resp);
            return 0;
        }
        nya_chat_response_free(&resp);

        for (size_t i = 0; i < ncalls; i++) {
            if (event_cb) event_cb("call", calls[i].name, calls[i].arguments_json, base_opts->userdata);
            char *t_out = NULL;
            int denied = 0;
            nya_tools_execute(&calls[i], auto_approve, confirm_cb, base_opts->userdata,
                              &t_out, &denied);
            if (event_cb) event_cb(denied ? "denied" : "result", calls[i].name, t_out, base_opts->userdata);

            nya_msg tmsg;
            memset(&tmsg, 0, sizeof(tmsg));
            tmsg.role = NYA_ROLE_TOOL;
            tmsg.provider = "local";
            tmsg.model = "nyaswarm-tool";
            tmsg.tool_call_id = calls[i].id;
            tmsg.tool_name = calls[i].name;
            tmsg.content = t_out ? t_out : "";
            nya_session_add_msg(session, &tmsg);
            free(t_out);
        }
        nya_tools_free_calls(calls, ncalls);
    }

    if (err_buf && err_cap) snprintf(err_buf, err_cap, "Max tool loop depth (8) reached");
    return 0;
}
