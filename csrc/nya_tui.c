#define _POSIX_C_SOURCE 200809L
#include "nya_tui.h"
#include "nya_json.h"

#include <ctype.h>
#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>

/* Pink TrueColor Palette ("Sakura Berry") */
#define C_RESET      "\033[0m"
#define C_BOLD       "\033[1m"
#define C_DIM        "\033[2m"
#define C_ITALIC     "\033[3m"
#define C_HOT_PINK   "\033[38;2;255;105;180m"
#define C_SAKURA     "\033[38;2;255;148;200m"
#define C_BERRY      "\033[38;2;255;46;147m"
#define C_BLUSH      "\033[38;2;255;214;236m"
#define C_ROSE       "\033[38;2;255;179;217m"
#define C_LAVENDER   "\033[38;2;216;166;255m"
#define C_MINT       "\033[38;2;134;239;194m"
#define C_PEACH      "\033[38;2;255;184;140m"
#define C_CORAL      "\033[38;2;255;92;122m"
#define C_MAUVE      "\033[38;2;148;108;134m"
#define C_GREY       "\033[2m\033[38;2;120;108;116m"
#define C_WHITE      "\033[38;2;255;245;250m"
#define C_BG_HEADER  "\033[48;2;38;16;31m"
#define C_BG_SEL     "\033[48;2;72;24;54m"
#define C_BG_MODAL   "\033[48;2;24;10;20m"
#define C_BG_CODE    "\033[48;2;32;15;27m"

#define COL(app, seq) ((app)->no_color ? "" : (seq))

typedef enum {
    MODAL_NONE = 0,
    MODAL_MODEL,
    MODAL_ADD_MODEL,
    MODAL_CONFIG,
    MODAL_CONTEXT,
    MODAL_SESSIONS,
    MODAL_HELP
} nya_modal_kind;

typedef struct {
    char **lines;
    size_t count;
    size_t cap;
} line_vec;

typedef struct {
    nya_app_state *app;
    struct termios orig_termios;
    int raw_enabled;
    int rows;
    int cols;

    /* Input editor */
    char input[4096];
    size_t in_len;
    size_t in_cur;
    char *history[64];
    size_t hist_count;
    int hist_pos;

    /* Viewport & notices */
    int scroll_off;
    int auto_follow;
    char status_note[320];
    int status_is_err;

    /* Live streaming buffers */
    int is_streaming;
    nya_buf stream_content;
    nya_buf stream_reasoning;
    char stream_tool_note[256];

    /* Modal state */
    nya_modal_kind modal;
    char modal_filter[128];
    int modal_prov_idx; /* -1 = all, else index in eco->providers */
    int modal_sel;
    int modal_scroll;
    int ctx_raw_mode;
    nya_session_info *sess_list;
    size_t sess_count;

    /* Add Model wizard state */
    int wiz_field; /* 0..8 */
    char wiz_prov[64];
    char wiz_id[128];
    char wiz_alias[64];
    char wiz_url[512];
    int wiz_stream;
    int wiz_tools;
    int wiz_reasoning;
    int wiz_vision;
} tui_ctx;

static volatile sig_atomic_t g_winch = 0;
static struct termios g_saved_termios;
static int g_saved_valid = 0;

static void on_sigwinch(int sig) {
    (void)sig;
    g_winch = 1;
}

static void restore_term_atexit(void) {
    if (g_saved_valid) {
        tcsetattr(STDIN_FILENO, TCSAFLUSH, &g_saved_termios);
        const char *seq = "\033[?1006l\033[?1000l\033[?25h\033[?1049l\033[0m";
        ssize_t unused = write(STDOUT_FILENO, seq, strlen(seq));
        (void)unused;
        g_saved_valid = 0;
    }
}

static void query_winsize(tui_ctx *t) {
    struct winsize ws;
    if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) == 0 && ws.ws_row > 8 && ws.ws_col > 20) {
        t->rows = ws.ws_row;
        t->cols = ws.ws_col;
    } else {
        t->rows = 24;
        t->cols = 80;
    }
}

static int enable_raw_mode(tui_ctx *t) {
    if (tcgetattr(STDIN_FILENO, &t->orig_termios) != 0) return -1;
    g_saved_termios = t->orig_termios;
    g_saved_valid = 1;
    atexit(restore_term_atexit);

    struct termios raw = t->orig_termios;
    raw.c_iflag &= (tcflag_t)~(BRKINT | ICRNL | INPCK | ISTRIP | IXON);
    raw.c_oflag &= (tcflag_t)~(OPOST);
    raw.c_cflag |= (tcflag_t)(CS8);
    raw.c_lflag &= (tcflag_t)~(ECHO | ICANON | IEXTEN | ISIG);
    raw.c_cc[VMIN] = 0;
    raw.c_cc[VTIME] = 1;
    if (tcsetattr(STDIN_FILENO, TCSAFLUSH, &raw) != 0) return -1;
    t->raw_enabled = 1;

    const char *enter = "\033[?1049h\033[?1000h\033[?1006h\033[?25h";
    ssize_t unused = write(STDOUT_FILENO, enter, strlen(enter));
    (void)unused;
    return 0;
}

static void disable_raw_mode(tui_ctx *t) {
    if (t->raw_enabled) {
        restore_term_atexit();
        t->raw_enabled = 0;
    }
}

/* UTF-8 helpers */
static size_t utf8_next(const char *s, uint32_t *cp_out) {
    const unsigned char *u = (const unsigned char *)s;
    if (!u[0]) {
        if (cp_out) *cp_out = 0;
        return 0;
    }
    if (u[0] < 0x80) {
        if (cp_out) *cp_out = u[0];
        return 1;
    }
    if ((u[0] & 0xE0) == 0xC0 && (u[1] & 0xC0) == 0x80) {
        if (cp_out) *cp_out = ((uint32_t)(u[0] & 0x1F) << 6) | (u[1] & 0x3F);
        return 2;
    }
    if ((u[0] & 0xF0) == 0xE0 && (u[1] & 0xC0) == 0x80 && (u[2] & 0xC0) == 0x80) {
        if (cp_out) {
            *cp_out = ((uint32_t)(u[0] & 0x0F) << 12) | ((uint32_t)(u[1] & 0x3F) << 6) |
                      (u[2] & 0x3F);
        }
        return 3;
    }
    if ((u[0] & 0xF8) == 0xF0 && (u[1] & 0xC0) == 0x80 && (u[2] & 0xC0) == 0x80 &&
        (u[3] & 0xC0) == 0x80) {
        if (cp_out) {
            *cp_out = ((uint32_t)(u[0] & 0x07) << 18) | ((uint32_t)(u[1] & 0x3F) << 12) |
                      ((uint32_t)(u[2] & 0x3F) << 6) | (u[3] & 0x3F);
        }
        return 4;
    }
    if (cp_out) *cp_out = '?';
    return 1;
}

static int cp_width(uint32_t cp) {
    if (cp == 0 || cp < 0x20 || (cp >= 0x7F && cp < 0xA0)) return 0;
    if ((cp >= 0x0300 && cp <= 0x036F) || (cp >= 0xFE00 && cp <= 0xFE0F)) return 0;
    if ((cp >= 0x1100 && cp <= 0x115F) || (cp >= 0x2E80 && cp <= 0xA4CF) ||
        (cp >= 0xAC00 && cp <= 0xD7A3) || (cp >= 0xF900 && cp <= 0xFAFF) ||
        (cp >= 0xFE10 && cp <= 0xFE6F) || (cp >= 0xFF00 && cp <= 0xFF60) ||
        (cp >= 0x1F300 && cp <= 0x1FAFF)) {
        return 2;
    }
    return 1;
}

static int str_display_width_plain(const char *s) {
    int w = 0;
    while (s && *s) {
        if (*s == '\033' && s[1] == '[') {
            s += 2;
            while (*s && *s != 'm') s++;
            if (*s == 'm') s++;
            continue;
        }
        uint32_t cp = 0;
        size_t adv = utf8_next(s, &cp);
        if (adv == 0) break;
        w += cp_width(cp);
        s += adv;
    }
    return w;
}

static void append_clipped_plain(nya_buf *out, const char *s, int max_cols, int *used_cols) {
    int w = 0;
    const char *p = s ? s : "";
    while (*p) {
        uint32_t cp = 0;
        size_t adv = utf8_next(p, &cp);
        if (adv == 0) break;
        if (cp == '\n' || cp == '\r' || cp == '\t') {
            if (w + 1 > max_cols) break;
            nya_buf_append_char(out, ' ');
            w += 1;
            p += adv;
            continue;
        }
        int cw = cp_width(cp);
        if (w + cw > max_cols) break;
        nya_buf_append(out, p, adv);
        w += cw;
        p += adv;
    }
    if (used_cols) *used_cols = w;
}

static void append_spaces(nya_buf *out, int n) {
    for (int i = 0; i < n; i++) nya_buf_append_char(out, ' ');
}

static void append_repeat(nya_buf *out, const char *s, int n) {
    for (int i = 0; i < n; i++) nya_buf_append_str(out, s);
}

static void lv_init(line_vec *v) {
    v->lines = NULL;
    v->count = 0;
    v->cap = 0;
}

static void lv_free(line_vec *v) {
    for (size_t i = 0; i < v->count; i++) free(v->lines[i]);
    free(v->lines);
    v->lines = NULL;
    v->count = 0;
    v->cap = 0;
}

static void lv_push(line_vec *v, const char *s) {
    if (v->count == v->cap) {
        size_t nc = v->cap ? v->cap * 2 : 64;
        char **nl = realloc(v->lines, nc * sizeof(char *));
        if (!nl) return;
        v->lines = nl;
        v->cap = nc;
    }
    v->lines[v->count++] = nya_strdup(s ? s : "");
}

static void push_wrapped_styled(line_vec *lv, const nya_app_state *app, const char *prefix_ansi,
                                const char *text_ansi, const char *text, int max_width,
                                int markdown_mode) {
    if (max_width < 12) max_width = 12;
    const char *p = (text && *text) ? text : "";
    int in_code_fence = 0;

    if (!*p) {
        nya_buf b;
        nya_buf_init(&b);
        nya_buf_append_str(&b, prefix_ansi);
        nya_buf_append_str(&b, COL(app, C_RESET));
        lv_push(lv, b.data);
        nya_buf_free(&b);
        return;
    }

    while (*p) {
        const char *nl = strchr(p, '\n');
        size_t seg_len = nl ? (size_t)(nl - p) : strlen(p);
        if (seg_len > 0 && p[seg_len - 1] == '\r') seg_len--;

        char *line_raw = nya_strndup(p, seg_len);
        if (markdown_mode && strncmp(line_raw, "```", 3) == 0) {
            in_code_fence = !in_code_fence;
            nya_buf cb;
            nya_buf_init(&cb);
            nya_buf_append_str(&cb, prefix_ansi);
            nya_buf_append_str(&cb, COL(app, C_MAUVE));
            nya_buf_append_str(&cb, in_code_fence ? "╭─ code: " : "╰───────");
            if (in_code_fence && line_raw[3]) {
                nya_buf_append_str(&cb, COL(app, C_SAKURA));
                nya_buf_append_str(&cb, line_raw + 3);
            }
            nya_buf_append_str(&cb, COL(app, C_RESET));
            lv_push(lv, cb.data);
            nya_buf_free(&cb);
            free(line_raw);
            if (!nl) break;
            p = nl + 1;
            continue;
        }

        const char *line_style = text_ansi;
        if (markdown_mode) {
            if (in_code_fence) line_style = COL(app, C_BG_CODE C_ROSE);
            else if (line_raw[0] == '#') line_style = COL(app, C_BOLD C_HOT_PINK);
            else if (line_raw[0] == '>' && line_raw[1] == ' ') line_style = COL(app, C_ITALIC C_LAVENDER);
        }

        if (line_raw[0] == '\0') {
            nya_buf b;
            nya_buf_init(&b);
            nya_buf_append_str(&b, prefix_ansi);
            nya_buf_append_str(&b, COL(app, C_RESET));
            lv_push(lv, b.data);
            nya_buf_free(&b);
        } else {
            const char *cur = line_raw;
            while (*cur) {
                const char *scan = cur;
                const char *last_space = NULL;
                int w = 0;
                while (*scan) {
                    uint32_t cp = 0;
                    size_t adv = utf8_next(scan, &cp);
                    if (adv == 0) break;
                    int cw = (cp == '\t') ? 2 : cp_width(cp);
                    if (w + cw > max_width) break;
                    if (cp == ' ') last_space = scan;
                    w += cw;
                    scan += adv;
                }
                const char *cut = scan;
                if (*scan && last_space && last_space > cur) {
                    cut = last_space;
                } else if (cut == cur) {
                    uint32_t cp = 0;
                    cut += utf8_next(cur, &cp);
                }

                nya_buf out;
                nya_buf_init(&out);
                nya_buf_append_str(&out, prefix_ansi);
                if (in_code_fence) {
                    nya_buf_append_str(&out, COL(app, C_MAUVE));
                    nya_buf_append_str(&out, "│ ");
                }
                nya_buf_append_str(&out, line_style);

                int bold = 0, code = 0;
                for (const char *q = cur; q < cut;) {
                    if (markdown_mode && !in_code_fence && q + 1 < cut && q[0] == '*' && q[1] == '*') {
                        bold = !bold;
                        nya_buf_append_str(&out, bold ? COL(app, C_BOLD C_HOT_PINK)
                                                      : COL(app, C_RESET));
                        if (!bold) nya_buf_append_str(&out, line_style);
                        q += 2;
                        continue;
                    }
                    if (markdown_mode && !in_code_fence && q[0] == '`') {
                        code = !code;
                        nya_buf_append_str(&out, code ? COL(app, C_BG_CODE C_ROSE)
                                                      : COL(app, C_RESET));
                        if (!code) {
                            nya_buf_append_str(&out, line_style);
                            if (bold) nya_buf_append_str(&out, COL(app, C_BOLD C_HOT_PINK));
                        }
                        q += 1;
                        continue;
                    }
                    if (*q == '\t') {
                        nya_buf_append_str(&out, "  ");
                        q++;
                    } else {
                        nya_buf_append_char(&out, *q++);
                    }
                }
                nya_buf_append_str(&out, COL(app, C_RESET));
                lv_push(lv, out.data);
                nya_buf_free(&out);

                cur = cut;
                while (*cur == ' ' && cut == last_space) {
                    cur++;
                    break;
                }
            }
        }
        free(line_raw);
        if (!nl) break;
        p = nl + 1;
    }
}

static void build_chat_lines(tui_ctx *t, line_vec *lv) {
    const nya_app_state *app = t->app;
    const nya_session *s = app->session;
    int wrap_w = t->cols - 6;
    if (wrap_w < 20) wrap_w = 20;

    if (s->msg_count == 0 && !t->is_streaming) {
        lv_push(lv, "");
        nya_buf b;
        nya_buf_init(&b);
        nya_buf_appendf(&b, "  %s✿ Welcome to nyaswarm%s %s(hot-reloadable JSON ecosystem · %zu providers · %zu models)%s",
                        COL(app, C_BOLD C_HOT_PINK), COL(app, C_RESET),
                        COL(app, C_ROSE), app->eco->provider_count, app->eco->model_count,
                        COL(app, C_RESET));
        lv_push(lv, b.data);
        nya_buf_clear(&b);
        nya_buf_appendf(&b, "  %sConfig:%s %s%s/{api.json,providers/*.json,models/*.json}%s",
                        COL(app, C_MAUVE), COL(app, C_RESET),
                        COL(app, C_BLUSH), app->base_dir, COL(app, C_RESET));
        lv_push(lv, b.data);
        nya_buf_clear(&b);
        nya_buf_appendf(&b, "  %sContext:%s %s%s%s",
                        COL(app, C_MAUVE), COL(app, C_RESET),
                        COL(app, C_BLUSH), s->jsonl_path, COL(app, C_RESET));
        lv_push(lv, b.data);
        nya_buf_clear(&b);
        nya_buf_appendf(&b, "  %sTips:%s %s/model%s switch/add/toggle · %s/config%s inspect endpoints · %s/reload%s hot-reload · %s/help%s",
                        COL(app, C_MAUVE), COL(app, C_RESET),
                        COL(app, C_SAKURA), COL(app, C_RESET),
                        COL(app, C_SAKURA), COL(app, C_RESET),
                        COL(app, C_SAKURA), COL(app, C_RESET),
                        COL(app, C_SAKURA), COL(app, C_RESET));
        lv_push(lv, b.data);
        nya_buf_free(&b);
        lv_push(lv, "");
        return;
    }

    char prev_prov[64] = "";
    char prev_mod[128] = "";

    for (size_t i = 0; i < s->msg_count; i++) {
        const nya_msg *m = &s->msgs[i];
        nya_buf hdr;
        nya_buf_init(&hdr);

        if (m->role == NYA_ROLE_USER) {
            nya_buf_appendf(&hdr, "  %s╭─ ✿ you%s %s#%d · %s%s",
                            COL(app, C_BOLD C_SAKURA), COL(app, C_RESET),
                            COL(app, C_MAUVE), m->id,
                            m->timestamp[10] ? m->timestamp + 11 : m->timestamp,
                            COL(app, C_RESET));
            lv_push(lv, hdr.data);
            if (m->image_path && m->image_path[0]) {
                nya_buf_clear(&hdr);
                nya_buf_appendf(&hdr, "  %s│%s %s📎 %s (%s)%s",
                                COL(app, C_SAKURA), COL(app, C_RESET),
                                COL(app, C_PEACH), m->image_path,
                                m->image_mime ? m->image_mime : "image",
                                COL(app, C_RESET));
                lv_push(lv, hdr.data);
            }
            char pref[96];
            snprintf(pref, sizeof(pref), "  %s│%s ", COL(app, C_SAKURA), COL(app, C_RESET));
            push_wrapped_styled(lv, app, pref, COL(app, C_BLUSH), m->content, wrap_w, 0);
            nya_buf_clear(&hdr);
            nya_buf_appendf(&hdr, "  %s╰─%s", COL(app, C_SAKURA), COL(app, C_RESET));
            lv_push(lv, hdr.data);
        } else if (m->role == NYA_ROLE_ASSISTANT) {
            const char *mp = m->provider ? m->provider : app->session->active_provider;
            const char *mm = m->model ? m->model : app->session->active_model;
            if (prev_mod[0] && (strcmp(prev_prov, mp) != 0 || strcmp(prev_mod, mm) != 0)) {
                nya_buf sw;
                nya_buf_init(&sw);
                nya_buf_appendf(&sw, "  %s── ✦ handoff to %s · %s ──%s",
                                COL(app, C_MAUVE), mp, mm, COL(app, C_RESET));
                lv_push(lv, sw.data);
                nya_buf_free(&sw);
            }
            snprintf(prev_prov, sizeof(prev_prov), "%s", mp);
            snprintf(prev_mod, sizeof(prev_mod), "%s", mm);

            nya_buf_appendf(&hdr, "  %s◈ %s%s %s· %s%s %s#%d%s",
                            COL(app, C_BOLD C_BERRY), mp, COL(app, C_RESET),
                            COL(app, C_HOT_PINK), mm, COL(app, C_RESET),
                            COL(app, C_MAUVE), m->id, COL(app, C_RESET));
            lv_push(lv, hdr.data);

            if (app->show_reasoning && m->reasoning && m->reasoning[0]) {
                nya_buf_clear(&hdr);
                nya_buf_appendf(&hdr, "    %s┊ 💭 reasoning%s",
                                COL(app, C_LAVENDER), COL(app, C_RESET));
                lv_push(lv, hdr.data);
                char rpref[96];
                snprintf(rpref, sizeof(rpref), "    %s┊%s ",
                         COL(app, C_MAUVE), COL(app, C_RESET));
                push_wrapped_styled(lv, app, rpref, COL(app, C_DIM C_LAVENDER),
                                    m->reasoning, wrap_w - 2, 0);
            }
            if (m->content && m->content[0]) {
                push_wrapped_styled(lv, app, "    ", COL(app, C_WHITE), m->content, wrap_w, 1);
            }
            if (m->tool_calls_json && m->tool_calls_json[0]) {
                nya_tool_call *calls = NULL;
                size_t nc = 0;
                if (nya_tools_parse_calls(m->tool_calls_json, &calls, &nc) == 0) {
                    for (size_t k = 0; k < nc; k++) {
                        nya_buf_clear(&hdr);
                        nya_buf_appendf(&hdr, "    %s⚙ call:%s %s%s%s %s%.80s%s",
                                        COL(app, C_PEACH), COL(app, C_RESET),
                                        COL(app, C_BOLD C_PEACH), calls[k].name, COL(app, C_RESET),
                                        COL(app, C_MAUVE), calls[k].arguments_json, COL(app, C_RESET));
                        lv_push(lv, hdr.data);
                    }
                }
                nya_tools_free_calls(calls, nc);
            }
            if (m->prompt_tokens > 0 || m->completion_tokens > 0 || m->latency_ms > 0) {
                nya_buf_clear(&hdr);
                nya_buf_appendf(&hdr, "    %s✦ %d→%d tok · %lldms%s",
                                COL(app, C_MAUVE), m->prompt_tokens, m->completion_tokens,
                                (long long)m->latency_ms, COL(app, C_RESET));
                lv_push(lv, hdr.data);
            }
        } else if (m->role == NYA_ROLE_TOOL) {
            nya_buf_appendf(&hdr, "    %s✓ tool:%s %s%s%s",
                            COL(app, C_MINT), COL(app, C_RESET),
                            COL(app, C_BOLD C_MINT),
                            m->tool_name ? m->tool_name : "tool",
                            COL(app, C_RESET));
            lv_push(lv, hdr.data);
            char preview[1200];
            snprintf(preview, sizeof(preview), "%s", m->content ? m->content : "");
            int nl_seen = 0;
            for (size_t p = 0; preview[p]; p++) {
                if (preview[p] == '\n' && ++nl_seen >= 10) {
                    snprintf(preview + p, sizeof(preview) - p, "\n... (full output in /context)");
                    break;
                }
            }
            char tpref[96];
            snprintf(tpref, sizeof(tpref), "    %s│%s ", COL(app, C_MAUVE), COL(app, C_RESET));
            push_wrapped_styled(lv, app, tpref, COL(app, C_MINT), preview, wrap_w - 2, 0);
        }
        nya_buf_free(&hdr);
        lv_push(lv, "");
    }

    if (t->is_streaming) {
        nya_buf hdr;
        nya_buf_init(&hdr);
        nya_buf_appendf(&hdr, "  %s◈ %s%s %s· %s%s %s(streaming...)%s",
                        COL(app, C_BOLD C_BERRY), app->provider_id, COL(app, C_RESET),
                        COL(app, C_HOT_PINK), app->model, COL(app, C_RESET),
                        COL(app, C_SAKURA), COL(app, C_RESET));
        lv_push(lv, hdr.data);
        if (app->show_reasoning && t->stream_reasoning.len > 0) {
            nya_buf_clear(&hdr);
            nya_buf_appendf(&hdr, "    %s┊ 💭 reasoning%s", COL(app, C_LAVENDER), COL(app, C_RESET));
            lv_push(lv, hdr.data);
            char rpref[96];
            snprintf(rpref, sizeof(rpref), "    %s┊%s ", COL(app, C_MAUVE), COL(app, C_RESET));
            push_wrapped_styled(lv, app, rpref, COL(app, C_DIM C_LAVENDER),
                                t->stream_reasoning.data, wrap_w - 2, 0);
        }
        if (t->stream_content.len > 0) {
            push_wrapped_styled(lv, app, "    ", COL(app, C_WHITE), t->stream_content.data, wrap_w, 1);
        } else if (t->stream_tool_note[0]) {
            nya_buf_clear(&hdr);
            nya_buf_appendf(&hdr, "    %s⚙ %s%s", COL(app, C_PEACH), t->stream_tool_note, COL(app, C_RESET));
            lv_push(lv, hdr.data);
        } else {
            nya_buf_clear(&hdr);
            nya_buf_appendf(&hdr, "    %s✿ thinking...%s", COL(app, C_SAKURA), COL(app, C_RESET));
            lv_push(lv, hdr.data);
        }
        nya_buf_free(&hdr);
    }
}

static size_t collect_filtered_models(const tui_ctx *t, size_t *idxs, size_t max_idxs) {
    size_t n = 0;
    const nya_ecosystem *eco = t->app->eco;
    const char *prov_filter = NULL;
    if (t->modal_prov_idx >= 0 && (size_t)t->modal_prov_idx < eco->provider_count) {
        prov_filter = eco->providers[t->modal_prov_idx].id;
    }
    for (size_t i = 0; i < eco->model_count && n < max_idxs; i++) {
        const nya_model_cfg *m = &eco->models[i];
        if (prov_filter && nya_strcasecmp(m->provider_id, prov_filter) != 0) continue;
        if (t->modal_filter[0]) {
            if (!nya_strcasestr(m->id, t->modal_filter) &&
                !nya_strcasestr(m->name, t->modal_filter) &&
                !nya_strcasestr(m->alias, t->modal_filter) &&
                !nya_strcasestr(m->provider_id, t->modal_filter)) {
                continue;
            }
        }
        idxs[n++] = i;
    }
    return n;
}

static void draw_box_line(nya_buf *f, const nya_app_state *app, int row, int col, int width,
                          const char *bg, const char *border_col, const char *left,
                          const char *content_ansi, const char *plain_text, const char *right) {
    nya_buf_appendf(f, "\033[%d;%dH%s%s%s", row, col, bg, border_col, left);
    nya_buf_append_str(f, content_ansi);
    int inner = width - 2;
    int used = 0;
    append_clipped_plain(f, plain_text, inner, &used);
    append_spaces(f, inner - used);
    nya_buf_appendf(f, "%s%s%s", border_col, right, COL(app, C_RESET));
}

static void init_wizard(tui_ctx *t) {
    t->modal = MODAL_ADD_MODEL;
    t->wiz_field = 1; /* start on Model ID since provider defaults to current */
    snprintf(t->wiz_prov, sizeof(t->wiz_prov), "%.63s", t->app->provider_id);
    t->wiz_id[0] = '\0';
    t->wiz_alias[0] = '\0';
    t->wiz_url[0] = '\0';
    const nya_provider_cfg *p = nya_ecosystem_find_provider(t->app->eco, t->wiz_prov);
    t->wiz_stream = p ? p->default_stream : 1;
    t->wiz_tools = p ? p->default_tools : 1;
    t->wiz_reasoning = p ? p->default_reasoning : 1;
    t->wiz_vision = 0;
}

static void render_modal(tui_ctx *t, nya_buf *f) {
    const nya_app_state *app = t->app;
    int mw = t->cols - 6;
    if (mw > 100) mw = 100;
    if (mw < 44) mw = t->cols - 2;
    int mh = t->rows - 6;
    if (mh > 26) mh = 26;
    if (mh < 13) mh = t->rows - 2;
    int col = (t->cols - mw) / 2 + 1;
    int row = (t->rows - mh) / 2 + 1;
    const char *bg = COL(app, C_BG_MODAL);
    const char *bd = COL(app, C_HOT_PINK);

    nya_buf_appendf(f, "\033[%d;%dH%s%s╭", row, col, bg, bd);
    append_repeat(f, "─", mw - 2);
    nya_buf_appendf(f, "╮%s", COL(app, C_RESET));

    if (t->modal == MODAL_MODEL) {
        char title[160];
        const char *pf = "all";
        if (t->modal_prov_idx >= 0 && (size_t)t->modal_prov_idx < app->eco->provider_count) {
            pf = app->eco->providers[t->modal_prov_idx].id;
        }
        snprintf(title, sizeof(title), " ✿ Models (%zu)  [Tab provider: %s]  [Ctrl+A add model]",
                 app->eco->model_count, pf);
        draw_box_line(f, app, row + 1, col, mw, bg, bd, "│", COL(app, C_BOLD C_HOT_PINK), title, "│");

        char fbar[160];
        snprintf(fbar, sizeof(fbar), " filter: %s_", t->modal_filter);
        draw_box_line(f, app, row + 2, col, mw, bg, bd, "│", COL(app, C_BLUSH), fbar, "│");

        size_t idxs[512];
        size_t cnt = collect_filtered_models(t, idxs, 512);
        if (t->modal_sel >= (int)cnt) t->modal_sel = cnt ? (int)cnt - 1 : 0;
        if (t->modal_sel < 0) t->modal_sel = 0;

        int list_h = mh - 5;
        if (t->modal_sel < t->modal_scroll) t->modal_scroll = t->modal_sel;
        if (t->modal_sel >= t->modal_scroll + list_h) t->modal_scroll = t->modal_sel - list_h + 1;

        for (int r = 0; r < list_h; r++) {
            size_t idx_pos = (size_t)(t->modal_scroll + r);
            if (idx_pos < cnt) {
                const nya_model_cfg *m = &app->eco->models[idxs[idx_pos]];
                int is_sel = ((int)idx_pos == t->modal_sel);
                int has_auth = nya_ecosystem_provider_has_auth(app->eco, m->provider_id);
                int is_cur = (nya_strcasecmp(m->provider_id, app->provider_id) == 0 &&
                              strcmp(m->id, app->model) == 0);
                char line[320];
                char badges[16];
                snprintf(badges, sizeof(badges), "%s%s%s%s",
                         m->stream ? "S" : "-",
                         m->tools ? "T" : "-",
                         m->reasoning ? "R" : "-",
                         m->vision ? "V" : "-");
                snprintf(line, sizeof(line), " %s %-11s %-34s [%s] %s%s",
                         is_cur ? "●" : (has_auth ? " " : "×"),
                         m->provider_id,
                         m->id,
                         badges,
                         has_auth ? (m->alias[0] ? m->alias : "") : "[no token]",
                         (has_auth && m->chat_url[0]) ? " ✦url" : "");
                const char *fg = !has_auth
                                     ? COL(app, C_GREY)
                                     : (is_sel ? COL(app, C_BOLD C_WHITE) : COL(app, C_ROSE));
                draw_box_line(f, app, row + 3 + r, col, mw,
                              is_sel ? COL(app, C_BG_SEL) : bg, bd, "│", fg, line, "│");
            } else {
                draw_box_line(f, app, row + 3 + r, col, mw, bg, bd, "│",
                              COL(app, C_MAUVE),
                              cnt == 0 && r == 0 ? " (no models — press Ctrl+A to add one)" : "", "│");
            }
        }
        draw_box_line(f, app, row + mh - 2, col, mw, bg, bd, "│", COL(app, C_MAUVE),
                      " Enter select · Ctrl+A add · Ctrl+S stream · Ctrl+T tools · Ctrl+R live fetch", "│");
    } else if (t->modal == MODAL_ADD_MODEL) {
        draw_box_line(f, app, row + 1, col, mw, bg, bd, "│", COL(app, C_BOLD C_HOT_PINK),
                      " ✿ Add Model to .nyaswarm/models/<provider>.json", "│");
        const char *labels[9] = {
            "Provider ID", "Model ID", "Alias (opt)", "Endpoint URL override (opt)",
            "Stream (Space toggle)", "Tools (Space toggle)", "Reasoning (Space toggle)",
            "Vision (Space toggle)", "Save to JSON & Activate"
        };
        int list_h = mh - 4;
        for (int r = 0; r < list_h; r++) {
            if (r < 9) {
                char line[640];
                int sel = (t->wiz_field == r);
                if (r == 0) snprintf(line, sizeof(line), "   %-28s : %s%s", labels[r], t->wiz_prov, sel ? "_" : "");
                else if (r == 1) snprintf(line, sizeof(line), "   %-28s : %s%s", labels[r], t->wiz_id, sel ? "_" : "");
                else if (r == 2) snprintf(line, sizeof(line), "   %-28s : %s%s", labels[r], t->wiz_alias, sel ? "_" : "");
                else if (r == 3) snprintf(line, sizeof(line), "   %-28s : %s%s", labels[r], t->wiz_url, sel ? "_" : "");
                else if (r == 4) snprintf(line, sizeof(line), "   %-28s : [%s]", labels[r], t->wiz_stream ? "true" : "false");
                else if (r == 5) snprintf(line, sizeof(line), "   %-28s : [%s]", labels[r], t->wiz_tools ? "true" : "false");
                else if (r == 6) snprintf(line, sizeof(line), "   %-28s : [%s]", labels[r], t->wiz_reasoning ? "true" : "false");
                else if (r == 7) snprintf(line, sizeof(line), "   %-28s : [%s]", labels[r], t->wiz_vision ? "true" : "false");
                else snprintf(line, sizeof(line), "   >> [ Save to %s/models/%s.json ] <<",
                              app->base_dir, t->wiz_prov[0] ? t->wiz_prov : "custom");

                draw_box_line(f, app, row + 2 + r, col, mw,
                              sel ? COL(app, C_BG_SEL) : bg, bd, "│",
                              sel ? COL(app, C_BOLD C_WHITE) : (r == 8 ? COL(app, C_MINT) : COL(app, C_ROSE)),
                              line, "│");
            } else {
                draw_box_line(f, app, row + 2 + r, col, mw, bg, bd, "│", COL(app, C_MAUVE), "", "│");
            }
        }
        draw_box_line(f, app, row + mh - 2, col, mw, bg, bd, "│", COL(app, C_MAUVE),
                      " ↑↓/Tab field · Space toggle bool · Enter save · Esc cancel", "│");
    } else if (t->modal == MODAL_CONFIG) {
        char title[560];
        snprintf(title, sizeof(title), " ◈ Ecosystem Config (%s) [Hot-Reload Enabled]", app->base_dir);
        draw_box_line(f, app, row + 1, col, mw, bg, bd, "│", COL(app, C_BOLD C_HOT_PINK), title, "│");

        line_vec clv;
        lv_init(&clv);
        {
            nya_buf ilb;
            nya_buf_init(&ilb);
            nya_buf_appendf(&ilb, " Manual (ASD-STE100): %s/MANUAL.md", app->base_dir);
            lv_push(&clv, ilb.data);
            nya_buf_clear(&ilb);
            nya_buf_appendf(&ilb, " Instructions: %s (%zu chars)",
                            app->eco->instructions_path,
                            app->eco->default_instructions ? strlen(app->eco->default_instructions) : 0);
            lv_push(&clv, ilb.data);
            nya_buf_free(&ilb);
        }
        lv_push(&clv, " Providers (providers/*.json + api.json):");
        for (size_t i = 0; i < app->eco->provider_count; i++) {
            const nya_provider_cfg *p = &app->eco->providers[i];
            const char *ah = NULL, *ap = NULL;
            const char *k = nya_ecosystem_resolve_api_key(app->eco, p->id, &ah, &ap);
            nya_buf lb;
            nya_buf_init(&lb);
            nya_buf_appendf(&lb, "   %-11s key=%-7s mode=%-17s %s",
                            p->id, k ? "SET" : "MISSING", p->reasoning_mode, p->chat_url);
            lv_push(&clv, lb.data);
            nya_buf_free(&lb);
        }
        lv_push(&clv, " Models (models/*.json — [S]tream [T]ools [R]eason [V]ision):");
        for (size_t i = 0; i < app->eco->model_count; i++) {
            const nya_model_cfg *m = &app->eco->models[i];
            nya_buf lb;
            nya_buf_init(&lb);
            nya_buf_appendf(&lb, "   %-11s %-34s [%s%s%s%s] %s",
                            m->provider_id, m->id,
                            m->stream ? "S" : "-", m->tools ? "T" : "-",
                            m->reasoning ? "R" : "-", m->vision ? "V" : "-",
                            m->chat_url[0] ? m->chat_url : m->source_file);
            lv_push(&clv, lb.data);
            nya_buf_free(&lb);
        }

        int list_h = mh - 4;
        if (t->modal_scroll > (int)clv.count - list_h) t->modal_scroll = (int)clv.count - list_h;
        if (t->modal_scroll < 0) t->modal_scroll = 0;
        for (int r = 0; r < list_h; r++) {
            size_t idx = (size_t)(t->modal_scroll + r);
            draw_box_line(f, app, row + 2 + r, col, mw, bg, bd, "│",
                          COL(app, C_ROSE), idx < clv.count ? clv.lines[idx] : "", "│");
        }
        lv_free(&clv);
        draw_box_line(f, app, row + mh - 2, col, mw, bg, bd, "│", COL(app, C_MAUVE),
                      " ↑↓ scroll · r hot-reload from disk · Esc close", "│");
    } else if (t->modal == MODAL_CONTEXT) {
        char title[1200];
        snprintf(title, sizeof(title), " ◈ Transparent Context [%s] (%s)",
                 t->ctx_raw_mode ? "Raw JSONL" : "Summary", app->session->jsonl_path);
        draw_box_line(f, app, row + 1, col, mw, bg, bd, "│", COL(app, C_BOLD C_HOT_PINK), title, "│");

        char meta[384];
        snprintf(meta, sizeof(meta), " session=%s · msgs=%zu · size=%zu B · active=%s:%s",
                 app->session->session_id, app->session->msg_count, app->session->file_bytes,
                 app->session->active_provider, app->session->active_model);
        draw_box_line(f, app, row + 2, col, mw, bg, bd, "│", COL(app, C_BLUSH), meta, "│");

        line_vec clv;
        lv_init(&clv);
        if (t->ctx_raw_mode) {
            char *raw = NULL;
            size_t rlen = 0;
            if (nya_load_file(app->session->jsonl_path, &raw, &rlen) == 0 && raw) {
                char *p = raw;
                int lno = 1;
                while (*p) {
                    char *nl = strchr(p, '\n');
                    if (nl) *nl = '\0';
                    if (*p) {
                        nya_buf lb;
                        nya_buf_init(&lb);
                        nya_buf_appendf(&lb, " %2d: %s", lno++, p);
                        lv_push(&clv, lb.data);
                        nya_buf_free(&lb);
                    }
                    if (!nl) break;
                    p = nl + 1;
                }
                free(raw);
            }
        } else {
            for (size_t i = 0; i < app->session->msg_count; i++) {
                const nya_msg *m = &app->session->msgs[i];
                nya_buf lb;
                nya_buf_init(&lb);
                nya_buf_appendf(&lb, " #%d [%s] (%s/%s) %.55s",
                                m->id, nya_role_str(m->role),
                                m->provider ? m->provider : "-",
                                m->model ? m->model : "-",
                                m->content ? m->content : "");
                for (size_t k = 0; k < lb.len; k++) {
                    if (lb.data[k] == '\n' || lb.data[k] == '\r') lb.data[k] = ' ';
                }
                lv_push(&clv, lb.data);
                nya_buf_free(&lb);
            }
            if (clv.count == 0) lv_push(&clv, " (empty session — send a message to populate JSONL)");
        }

        int list_h = mh - 5;
        if (t->modal_scroll > (int)clv.count - list_h) t->modal_scroll = (int)clv.count - list_h;
        if (t->modal_scroll < 0) t->modal_scroll = 0;

        for (int r = 0; r < list_h; r++) {
            size_t idx = (size_t)(t->modal_scroll + r);
            const char *txt = (idx < clv.count) ? clv.lines[idx] : "";
            draw_box_line(f, app, row + 3 + r, col, mw, bg, bd, "│",
                          COL(app, C_ROSE), txt, "│");
        }
        lv_free(&clv);
        draw_box_line(f, app, row + mh - 2, col, mw, bg, bd, "│", COL(app, C_MAUVE),
                      " ↑↓/PgUp/PgDn scroll · v toggle Raw JSONL/Summary · m export .md · Esc close", "│");
    } else if (t->modal == MODAL_SESSIONS) {
        draw_box_line(f, app, row + 1, col, mw, bg, bd, "│", COL(app, C_BOLD C_HOT_PINK),
                      " ✿ Saved Sessions (.nyaswarm/sessions/*.jsonl)", "│");
        int list_h = mh - 4;
        if (t->modal_sel >= (int)t->sess_count) t->modal_sel = t->sess_count ? (int)t->sess_count - 1 : 0;
        if (t->modal_sel < 0) t->modal_sel = 0;
        if (t->modal_sel < t->modal_scroll) t->modal_scroll = t->modal_sel;
        if (t->modal_sel >= t->modal_scroll + list_h) t->modal_scroll = t->modal_sel - list_h + 1;

        for (int r = 0; r < list_h; r++) {
            size_t idx = (size_t)(t->modal_scroll + r);
            if (idx < t->sess_count) {
                const nya_session_info *si = &t->sess_list[idx];
                int is_sel = ((int)idx == t->modal_sel);
                int is_cur = (strcmp(si->session_id, app->session->session_id) == 0);
                char line[256];
                snprintf(line, sizeof(line), " %s %-17s %2zu msgs %5zuB  %-10s %.26s",
                         is_cur ? "●" : " ", si->session_id, si->msg_count,
                         si->file_bytes, si->last_provider, si->preview);
                draw_box_line(f, app, row + 2 + r, col, mw,
                              is_sel ? COL(app, C_BG_SEL) : bg, bd, "│",
                              is_sel ? COL(app, C_BOLD C_WHITE) : COL(app, C_ROSE), line, "│");
            } else {
                draw_box_line(f, app, row + 2 + r, col, mw, bg, bd, "│",
                              COL(app, C_MAUVE),
                              (t->sess_count == 0 && r == 0) ? " (no saved sessions)" : "", "│");
            }
        }
        draw_box_line(f, app, row + mh - 2, col, mw, bg, bd, "│", COL(app, C_MAUVE),
                      " ↑↓ select · Enter resume session · n new session · Esc close", "│");
    } else if (t->modal == MODAL_HELP) {
        static const char *help_lines[] = {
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
            " Keys: PgUp/PgDn scroll · Tab autocomplete · Ctrl+O picker · Esc stop/close",
            NULL
        };
        draw_box_line(f, app, row + 1, col, mw, bg, bd, "│", COL(app, C_BOLD C_HOT_PINK),
                      " ✿ nyaswarm Help & Keybindings", "│");
        int list_h = mh - 4;
        for (int r = 0; r < list_h; r++) {
            const char *txt = "";
            if (r < 12 && help_lines[r]) txt = help_lines[r];
            draw_box_line(f, app, row + 2 + r, col, mw, bg, bd, "│",
                          COL(app, C_BLUSH), txt, "│");
        }
        draw_box_line(f, app, row + mh - 2, col, mw, bg, bd, "│", COL(app, C_MAUVE),
                      " Press Esc or Enter to close", "│");
    }

    nya_buf_appendf(f, "\033[%d;%dH%s%s╰", row + mh - 1, col, bg, bd);
    append_repeat(f, "─", mw - 2);
    nya_buf_appendf(f, "╯%s", COL(app, C_RESET));
}

static void render_frame(tui_ctx *t) {
    const nya_app_state *app = t->app;
    query_winsize(t);
    nya_buf f;
    nya_buf_init(&f);
    nya_buf_append_str(&f, "\033[?2026h\033[H");

    const nya_model_cfg *mc = nya_ecosystem_find_model(app->eco, app->model, app->provider_id);
    int eff_stream = app->stream && (mc ? mc->stream : 1);
    int eff_tools = app->tools_enabled && (mc ? mc->tools : 1);
    int eff_reas = app->reasoning_enabled && (mc ? mc->reasoning : 1);

    char h1[256], h2[1280], h3[256];
    snprintf(h1, sizeof(h1), " ✿ (=^･ω･^=) nyaswarm   [%s] %s",
             app->provider_id, app->model);
    snprintf(h2, sizeof(h2), " ctx: %s (%zu msgs · %.1f KB)  |  stream:%s tools:%s reason:%s",
             app->session->jsonl_path, app->session->msg_count,
             (double)app->session->file_bytes / 1024.0,
             eff_stream ? "on" : "off",
             eff_tools ? "on" : "off",
             eff_reas ? "on" : "off");
    snprintf(h3, sizeof(h3), " /model · /add-model · /config · /reload · /context · /sessions · /swarm · /help");

    draw_box_line(&f, app, 1, 1, t->cols, COL(app, C_BG_HEADER), COL(app, C_HOT_PINK),
                  "╭", COL(app, C_BOLD C_HOT_PINK), h1, "╮");
    draw_box_line(&f, app, 2, 1, t->cols, COL(app, C_BG_HEADER), COL(app, C_HOT_PINK),
                  "│", COL(app, C_BLUSH), h2, "│");
    draw_box_line(&f, app, 3, 1, t->cols, COL(app, C_BG_HEADER), COL(app, C_HOT_PINK),
                  "╰", COL(app, C_MAUVE), h3, "╯");

    int vp_top = 4;
    int vp_rows = t->rows - 7;
    if (vp_rows < 2) vp_rows = 2;

    line_vec lv;
    lv_init(&lv);
    build_chat_lines(t, &lv);

    int total = (int)lv.count;
    int max_scroll = total > vp_rows ? total - vp_rows : 0;
    if (t->auto_follow) t->scroll_off = 0;
    if (t->scroll_off > max_scroll) t->scroll_off = max_scroll;
    if (t->scroll_off < 0) t->scroll_off = 0;
    int start_line = max_scroll - t->scroll_off;

    for (int r = 0; r < vp_rows; r++) {
        nya_buf_appendf(&f, "\033[%d;1H\033[2K", vp_top + r);
        int idx = start_line + r;
        if (idx >= 0 && idx < total) {
            nya_buf_append_str(&f, lv.lines[idx]);
        }
        if (max_scroll > 0) {
            int thumb = (start_line * (vp_rows - 1)) / max_scroll;
            nya_buf_appendf(&f, "\033[%d;%dH%s%s%s", vp_top + r, t->cols,
                            (r == thumb) ? COL(app, C_HOT_PINK) : COL(app, C_MAUVE),
                            (r == thumb) ? "┃" : "┆", COL(app, C_RESET));
        }
    }
    lv_free(&lv);

    int status_row = t->rows - 3;
    nya_buf_appendf(&f, "\033[%d;1H\033[2K", status_row);
    if (t->is_streaming) {
        nya_buf_appendf(&f, " %s✦ streaming from %s (%s)... press Esc to stop%s",
                        COL(app, C_BERRY), app->provider_id, app->model, COL(app, C_RESET));
    } else if (t->status_note[0]) {
        nya_buf_appendf(&f, " %s%s%s",
                        t->status_is_err ? COL(app, C_CORAL) : COL(app, C_MINT),
                        t->status_note, COL(app, C_RESET));
    } else if (app->attached_image[0]) {
        nya_buf_appendf(&f, " %s📎 image attached for next turn: %s (/detach to clear)%s",
                        COL(app, C_PEACH), app->attached_image, COL(app, C_RESET));
    } else if (t->scroll_off > 0) {
        nya_buf_appendf(&f, " %s↑ scrolled +%d lines (PgDn to jump to bottom)%s",
                        COL(app, C_SAKURA), t->scroll_off, COL(app, C_RESET));
    } else {
        nya_buf_appendf(&f, " %s✿ ready · hot-reload active on %s · Ctrl+O model picker%s",
                        COL(app, C_MAUVE), app->base_dir, COL(app, C_RESET));
    }

    int in_top = t->rows - 2;
    nya_buf_appendf(&f, "\033[%d;1H%s╭", in_top, COL(app, C_HOT_PINK));
    append_repeat(&f, "─", t->cols - 2);
    nya_buf_appendf(&f, "╮%s", COL(app, C_RESET));

    const char *prompt = " nya ❯ ";
    int prompt_w = 7;
    int box_inner_w = t->cols - 2 - prompt_w;
    if (box_inner_w < 8) box_inner_w = 8;

    size_t view_start = 0;
    if ((int)t->in_cur >= box_inner_w) {
        view_start = t->in_cur - (size_t)box_inner_w + 1;
        while (view_start < t->in_cur && (((unsigned char)t->input[view_start] & 0xC0) == 0x80)) {
            view_start++;
        }
    }

    nya_buf_appendf(&f, "\033[%d;1H%s│%s%s%s%s",
                    in_top + 1, COL(app, C_HOT_PINK), COL(app, C_BOLD C_BERRY),
                    prompt, COL(app, C_WHITE), "");
    int drawn = 0;
    const char *vis = t->input + view_start;
    append_clipped_plain(&f, vis, box_inner_w, &drawn);
    append_spaces(&f, box_inner_w - drawn);
    nya_buf_appendf(&f, "%s│%s", COL(app, C_HOT_PINK), COL(app, C_RESET));

    nya_buf_appendf(&f, "\033[%d;1H%s╰", in_top + 2, COL(app, C_HOT_PINK));
    append_repeat(&f, "─", t->cols - 2);
    nya_buf_appendf(&f, "╯%s", COL(app, C_RESET));

    if (t->modal != MODAL_NONE) {
        render_modal(t, &f);
    }

    if (t->modal == MODAL_NONE && !t->is_streaming) {
        char prefix_tmp[4096];
        size_t clen = (t->in_cur > view_start) ? (t->in_cur - view_start) : 0;
        if (clen >= sizeof(prefix_tmp)) clen = sizeof(prefix_tmp) - 1;
        memcpy(prefix_tmp, t->input + view_start, clen);
        prefix_tmp[clen] = '\0';
        int cur_x = 1 + 1 + prompt_w + str_display_width_plain(prefix_tmp);
        if (cur_x > t->cols - 1) cur_x = t->cols - 1;
        nya_buf_appendf(&f, "\033[%d;%dH\033[?25h", in_top + 1, cur_x);
    } else {
        nya_buf_append_str(&f, "\033[?25l");
    }

    nya_buf_append_str(&f, "\033[?2026l");
    ssize_t unused = write(STDOUT_FILENO, f.data, f.len);
    (void)unused;
    nya_buf_free(&f);
}

enum {
    KEY_NONE = 0,
    KEY_ESC = 27,
    KEY_ENTER = 1000,
    KEY_BACKSPACE,
    KEY_TAB,
    KEY_UP,
    KEY_DOWN,
    KEY_LEFT,
    KEY_RIGHT,
    KEY_HOME,
    KEY_END,
    KEY_DEL,
    KEY_PGUP,
    KEY_PGDN,
    KEY_MOUSE_UP,
    KEY_MOUSE_DOWN
};

static int read_key_timeout(int timeout_ms) {
    struct pollfd pfd = { .fd = STDIN_FILENO, .events = POLLIN, .revents = 0 };
    int pr = poll(&pfd, 1, timeout_ms);
    if (pr <= 0) return KEY_NONE;
    unsigned char c = 0;
    if (read(STDIN_FILENO, &c, 1) != 1) return KEY_NONE;
    if (c == '\r' || c == '\n') return KEY_ENTER;
    if (c == 127 || c == 8) return KEY_BACKSPACE;
    if (c == '\t') return KEY_TAB;
    if (c == 27) {
        struct pollfd p2 = { .fd = STDIN_FILENO, .events = POLLIN, .revents = 0 };
        if (poll(&p2, 1, 20) <= 0) return KEY_ESC;
        unsigned char seq[6] = {0};
        if (read(STDIN_FILENO, &seq[0], 1) != 1) return KEY_ESC;
        if (seq[0] == '[') {
            if (poll(&p2, 1, 20) <= 0) return KEY_ESC;
            if (read(STDIN_FILENO, &seq[1], 1) != 1) return KEY_ESC;
            if (seq[1] == 'M') {
                unsigned char m3[3] = {0};
                for (int i = 0; i < 3; i++) {
                    if (poll(&p2, 1, 20) <= 0 || read(STDIN_FILENO, &m3[i], 1) != 1) return KEY_NONE;
                }
                int btn = (int)(unsigned char)(m3[0] - 32);
                if ((btn & 0x43) == 64) return KEY_MOUSE_UP;
                if ((btn & 0x43) == 65) return KEY_MOUSE_DOWN;
                return KEY_NONE;
            }
            if ((seq[1] >= '0' && seq[1] <= '9') || seq[1] == '<' || seq[1] == '?') {
                char csi[32];
                size_t clen = 0;
                csi[clen++] = (char)seq[1];
                while (clen + 1 < sizeof(csi)) {
                    if (poll(&p2, 1, 20) <= 0) break;
                    unsigned char ch = 0;
                    if (read(STDIN_FILENO, &ch, 1) != 1) break;
                    csi[clen++] = (char)ch;
                    if (ch >= 0x40 && ch <= 0x7E) break;
                }
                csi[clen] = '\0';
                if (csi[0] == '<' && (csi[clen - 1] == 'M' || csi[clen - 1] == 'm')) {
                    int btn = atoi(csi + 1);
                    if (btn == 64) return KEY_MOUSE_UP;
                    if (btn == 65) return KEY_MOUSE_DOWN;
                    return KEY_NONE;
                }
                if (csi[clen - 1] == '~') {
                    switch (csi[0]) {
                        case '1': case '7': return KEY_HOME;
                        case '3': return KEY_DEL;
                        case '4': case '8': return KEY_END;
                        case '5': return KEY_PGUP;
                        case '6': return KEY_PGDN;
                    }
                }
                return KEY_NONE;
            } else {
                switch (seq[1]) {
                    case 'A': return KEY_UP;
                    case 'B': return KEY_DOWN;
                    case 'C': return KEY_RIGHT;
                    case 'D': return KEY_LEFT;
                    case 'H': return KEY_HOME;
                    case 'F': return KEY_END;
                }
            }
        } else if (seq[0] == 'O') {
            if (poll(&p2, 1, 20) <= 0) return KEY_ESC;
            if (read(STDIN_FILENO, &seq[1], 1) != 1) return KEY_ESC;
            switch (seq[1]) {
                case 'H': return KEY_HOME;
                case 'F': return KEY_END;
            }
        }
        return KEY_ESC;
    }
    return (int)c;
}

static void tui_on_delta(nya_delta_kind kind, const char *text, void *userdata) {
    tui_ctx *t = (tui_ctx *)userdata;
    if (kind == NYA_DELTA_CONTENT) nya_buf_append_str(&t->stream_content, text);
    else if (kind == NYA_DELTA_REASONING) nya_buf_append_str(&t->stream_reasoning, text);
    t->auto_follow = 1;
    render_frame(t);
}

static int tui_on_cancel_poll(void *userdata) {
    tui_ctx *t = (tui_ctx *)userdata;
    if (g_winch) {
        g_winch = 0;
        render_frame(t);
    }
    struct pollfd pfd = { .fd = STDIN_FILENO, .events = POLLIN, .revents = 0 };
    if (poll(&pfd, 1, 0) > 0) {
        unsigned char c = 0;
        if (read(STDIN_FILENO, &c, 1) == 1) {
            if (c == 27 || c == 3) return 1;
        }
    }
    return 0;
}

static int tui_confirm_tool(const char *tool_name, const char *summary, void *userdata) {
    tui_ctx *t = (tui_ctx *)userdata;
    const nya_app_state *app = t->app;
    query_winsize(t);
    nya_buf f;
    nya_buf_init(&f);
    int mw = t->cols - 8;
    if (mw > 76) mw = 76;
    if (mw < 36) mw = t->cols - 2;
    int col = (t->cols - mw) / 2 + 1;
    int row = t->rows / 2 - 2;
    if (row < 4) row = 4;
    const char *bg = COL(app, C_BG_MODAL);
    const char *bd = COL(app, C_PEACH);

    nya_buf_appendf(&f, "\033[%d;%dH%s%s╭", row, col, bg, bd);
    append_repeat(&f, "─", mw - 2);
    nya_buf_appendf(&f, "╮%s", COL(app, C_RESET));

    char h[96];
    snprintf(h, sizeof(h), " ⚙ Tool Approval Required: %s", tool_name);
    draw_box_line(&f, app, row + 1, col, mw, bg, bd, "│", COL(app, C_BOLD C_PEACH), h, "│");
    draw_box_line(&f, app, row + 2, col, mw, bg, bd, "│", COL(app, C_BLUSH), summary, "│");
    draw_box_line(&f, app, row + 3, col, mw, bg, bd, "│", COL(app, C_MINT),
                  " [y] Allow once   [a] Auto-approve session   [n/Esc] Deny", "│");
    nya_buf_appendf(&f, "\033[%d;%dH%s%s╰", row + 4, col, bg, bd);
    append_repeat(&f, "─", mw - 2);
    nya_buf_appendf(&f, "╯%s", COL(app, C_RESET));
    ssize_t unused = write(STDOUT_FILENO, f.data, f.len);
    (void)unused;
    nya_buf_free(&f);

    for (;;) {
        int k = read_key_timeout(100);
        if (k == 'y' || k == 'Y') return 1;
        if (k == 'a' || k == 'A') {
            t->app->auto_approve = 1;
            return 1;
        }
        if (k == 'n' || k == 'N' || k == KEY_ESC || k == 3) return 0;
    }
}

static void tui_tool_event(const char *kind, const char *tool_name, const char *detail,
                           void *userdata) {
    tui_ctx *t = (tui_ctx *)userdata;
    if (strcmp(kind, "call") == 0) {
        snprintf(t->stream_tool_note, sizeof(t->stream_tool_note),
                 "running %s(%.120s)...", tool_name, detail ? detail : "");
    } else {
        t->stream_tool_note[0] = '\0';
        nya_buf_clear(&t->stream_content);
        nya_buf_clear(&t->stream_reasoning);
    }
    render_frame(t);
}

static void set_status(tui_ctx *t, int is_err, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(t->status_note, sizeof(t->status_note), fmt, ap);
    va_end(ap);
    t->status_is_err = is_err;
}

static void check_hot_reload(tui_ctx *t, int notify) {
    int reloaded = 0;
    if (nya_ecosystem_reload_if_changed(t->app->eco, &reloaded) == 0 && reloaded) {
        if (!t->app->system_overridden) {
            nya_session_set_system_prompt(t->app->session, t->app->eco->default_instructions);
        }
        if (notify) {
            set_status(t, 0, "✦ Hot-reloaded .nyaswarm config (%zu providers, %zu models)",
                       t->app->eco->provider_count, t->app->eco->model_count);
        }
    }
}

static void open_sessions_modal(tui_ctx *t) {
    nya_session_list_free(t->sess_list);
    t->sess_list = NULL;
    t->sess_count = 0;
    nya_session_list(t->app->base_dir, &t->sess_list, &t->sess_count);
    t->modal = MODAL_SESSIONS;
    t->modal_sel = 0;
    t->modal_scroll = 0;
}

static void switch_to_model(tui_ctx *t, const char *prov_id, const char *model_id) {
    snprintf(t->app->provider_id, sizeof(t->app->provider_id), "%.63s", prov_id);
    snprintf(t->app->model, sizeof(t->app->model), "%.127s", model_id);
    nya_session_record_switch(t->app->session, t->app->provider_id, t->app->model);
    set_status(t, 0, "Switched to [%s] %s (recorded in %s)",
               t->app->provider_id, t->app->model, t->app->session->jsonl_path);
}

static const char *first_model_for_provider(const nya_ecosystem *eco, const char *prov_id) {
    for (size_t i = 0; i < eco->model_count; i++) {
        if (nya_strcasecmp(eco->models[i].provider_id, prov_id) == 0) return eco->models[i].id;
    }
    return NULL;
}

static void run_swarm_query(tui_ctx *t, const char *prompt) {
    check_hot_reload(t, 0);
    nya_msg umsg;
    memset(&umsg, 0, sizeof(umsg));
    umsg.role = NYA_ROLE_USER;
    umsg.provider = "user";
    umsg.model = "local";
    umsg.content = (char *)prompt;
    nya_session_add_msg(t->app->session, &umsg);

    char orig_prov[64], orig_model[128];
    snprintf(orig_prov, sizeof(orig_prov), "%.63s", t->app->provider_id);
    snprintf(orig_model, sizeof(orig_model), "%.127s", t->app->model);

    int ok_count = 0;
    for (size_t p = 0; p < t->app->eco->provider_count; p++) {
        const nya_provider_cfg *pc = &t->app->eco->providers[p];
        const char *m = (nya_strcasecmp(pc->id, orig_prov) == 0)
                            ? orig_model
                            : first_model_for_provider(t->app->eco, pc->id);
        if (!m) continue;
        if (!nya_ecosystem_resolve_api_key(t->app->eco, pc->id, NULL, NULL) && pc->env_key[0]) {
            continue;
        }
        snprintf(t->app->provider_id, sizeof(t->app->provider_id), "%.63s", pc->id);
        snprintf(t->app->model, sizeof(t->app->model), "%.127s", m);
        t->is_streaming = 1;
        nya_buf_clear(&t->stream_content);
        nya_buf_clear(&t->stream_reasoning);
        t->stream_tool_note[0] = '\0';
        render_frame(t);

        nya_chat_opts opts = {
            .stream = t->app->stream,
            .reasoning = t->app->reasoning_enabled,
            .tools_enabled = 0,
            .temperature = -1.0,
            .max_tokens = 0,
            .tools_schema_json = NULL,
            .on_delta = tui_on_delta,
            .on_cancel_poll = tui_on_cancel_poll,
            .userdata = t
        };
        nya_chat_response resp;
        if (nya_provider_chat(t->app->eco, pc->id, m, t->app->session, &opts, &resp) == 0) {
            nya_msg am;
            memset(&am, 0, sizeof(am));
            am.role = NYA_ROLE_ASSISTANT;
            am.provider = (char *)pc->id;
            am.model = (char *)m;
            am.content = resp.content ? resp.content : "";
            am.reasoning = resp.reasoning;
            am.reasoning_raw_json = resp.reasoning_raw_json;
            am.prompt_tokens = resp.prompt_tokens;
            am.completion_tokens = resp.completion_tokens;
            am.latency_ms = resp.latency_ms;
            nya_session_add_msg(t->app->session, &am);
            ok_count++;
        } else {
            set_status(t, 1, "Swarm %s error: %.200s", pc->id, resp.error);
        }
        int was_cancelled = resp.cancelled;
        nya_chat_response_free(&resp);
        t->is_streaming = 0;
        if (was_cancelled) break;
    }

    snprintf(t->app->provider_id, sizeof(t->app->provider_id), "%.63s", orig_prov);
    snprintf(t->app->model, sizeof(t->app->model), "%.127s", orig_model);
    if (ok_count > 0) {
        set_status(t, 0, "Swarm complete: %d provider responses saved to context", ok_count);
    }
}

static int parse_inline_add_model(tui_ctx *t, const char *arg) {
    /* Format: <provider> <model_id> [alias=X] [url=URL] [stream=0|1] [tools=0|1] [reasoning=0|1] [vision=0|1] */
    char copy[1024];
    snprintf(copy, sizeof(copy), "%s", arg);
    char *tok = strtok(copy, " ");
    if (!tok) return -1;
    char prov[64];
    snprintf(prov, sizeof(prov), "%.63s", tok);
    tok = strtok(NULL, " ");
    if (!tok) return -1;

    const nya_provider_cfg *pc = nya_ecosystem_find_provider(t->app->eco, prov);
    nya_model_cfg mc;
    memset(&mc, 0, sizeof(mc));
    snprintf(mc.provider_id, sizeof(mc.provider_id), "%.63s", prov);
    snprintf(mc.id, sizeof(mc.id), "%.127s", tok);
    snprintf(mc.name, sizeof(mc.name), "%.127s", tok);
    mc.stream = pc ? pc->default_stream : 1;
    mc.tools = pc ? pc->default_tools : 1;
    mc.reasoning = pc ? pc->default_reasoning : 1;
    snprintf(mc.reasoning_mode, sizeof(mc.reasoning_mode), "%.31s", pc ? pc->reasoning_mode : "none");
    snprintf(mc.reasoning_effort, sizeof(mc.reasoning_effort), "%.31s", pc ? pc->reasoning_effort : "high");
    mc.preserve_reasoning_details = pc ? pc->preserve_reasoning_details : 0;
    mc.temperature = pc ? pc->default_temperature : -1.0;
    mc.top_p = pc ? pc->default_top_p : -1.0;
    mc.max_tokens = pc ? pc->default_max_tokens : 4096;

    while ((tok = strtok(NULL, " ")) != NULL) {
        if (strncmp(tok, "alias=", 6) == 0) snprintf(mc.alias, sizeof(mc.alias), "%.63s", tok + 6);
        else if (strncmp(tok, "url=", 4) == 0) snprintf(mc.chat_url, sizeof(mc.chat_url), "%.511s", tok + 4);
        else if (strncmp(tok, "stream=", 7) == 0) mc.stream = atoi(tok + 7) != 0;
        else if (strncmp(tok, "tools=", 6) == 0) mc.tools = atoi(tok + 6) != 0;
        else if (strncmp(tok, "reasoning=", 10) == 0) mc.reasoning = atoi(tok + 10) != 0;
        else if (strncmp(tok, "vision=", 7) == 0) mc.vision = atoi(tok + 7) != 0;
    }

    if (nya_ecosystem_save_model(t->app->eco, &mc, NULL) != 0) return -1;
    switch_to_model(t, mc.provider_id, mc.id);
    return 0;
}

static int parse_inline_add_provider(tui_ctx *t, const char *arg) {
    char copy[1024];
    snprintf(copy, sizeof(copy), "%s", arg);
    char *id = strtok(copy, " ");
    char *url = strtok(NULL, " ");
    if (!id || !url) return -1;

    nya_provider_cfg p;
    memset(&p, 0, sizeof(p));
    snprintf(p.id, sizeof(p.id), "%.63s", id);
    snprintf(p.name, sizeof(p.name), "%.127s", id);
    snprintf(p.chat_url, sizeof(p.chat_url), "%.511s", url);
    snprintf(p.auth_header, sizeof(p.auth_header), "Authorization");
    snprintf(p.auth_prefix, sizeof(p.auth_prefix), "Bearer ");
    snprintf(p.reasoning_mode, sizeof(p.reasoning_mode), "none");
    snprintf(p.reasoning_effort, sizeof(p.reasoning_effort), "high");
    p.default_stream = 1;
    p.default_tools = 1;
    p.default_reasoning = 1;
    p.default_temperature = -1.0;
    p.default_top_p = -1.0;
    p.default_max_tokens = 4096;

    char *tok;
    while ((tok = strtok(NULL, " ")) != NULL) {
        if (strncmp(tok, "env=", 4) == 0) snprintf(p.env_key, sizeof(p.env_key), "%.63s", tok + 4);
        else if (strncmp(tok, "models_url=", 11) == 0) snprintf(p.models_url, sizeof(p.models_url), "%.511s", tok + 11);
        else if (strncmp(tok, "reasoning_mode=", 15) == 0) snprintf(p.reasoning_mode, sizeof(p.reasoning_mode), "%.31s", tok + 15);
    }

    if (nya_ecosystem_save_provider(t->app->eco, &p) != 0) return -1;
    if (p.env_key[0]) {
        char ev[70];
        snprintf(ev, sizeof(ev), "$%s", p.env_key);
        nya_ecosystem_set_api_key(t->app->eco, p.id, ev);
    }
    set_status(t, 0, "Saved provider '%s' -> %s/providers/%s.json", p.id, t->app->base_dir, p.id);
    return 0;
}

static int handle_slash_command(tui_ctx *t, const char *cmd_line) {
    char buf[4096];
    snprintf(buf, sizeof(buf), "%s", cmd_line);
    char *arg = strchr(buf, ' ');
    if (arg) {
        *arg++ = '\0';
        while (*arg == ' ') arg++;
    }

    if (strcmp(buf, "/quit") == 0 || strcmp(buf, "/exit") == 0 || strcmp(buf, "/q") == 0) {
        return 1;
    }
    if (strcmp(buf, "/help") == 0 || strcmp(buf, "/?") == 0) {
        t->modal = MODAL_HELP;
        return 0;
    }
    if (strcmp(buf, "/reload") == 0) {
        nya_ecosystem_load(t->app->eco, t->app->base_dir);
        if (!t->app->system_overridden) {
            nya_session_set_system_prompt(t->app->session, t->app->eco->default_instructions);
        }
        set_status(t, 0, "Reloaded %s (%zu providers, %zu models)",
                   t->app->base_dir, t->app->eco->provider_count, t->app->eco->model_count);
        return 0;
    }
    if (strcmp(buf, "/reset-defaults") == 0) {
        nya_ecosystem_write_defaults(t->app->base_dir, 1);
        nya_ecosystem_load(t->app->eco, t->app->base_dir);
        set_status(t, 0, "Reset default providers, models, and MANUAL.md in %s", t->app->base_dir);
        return 0;
    }
    if (strcmp(buf, "/config") == 0) {
        check_hot_reload(t, 0);
        t->modal = MODAL_CONFIG;
        t->modal_scroll = 0;
        return 0;
    }
    if (strcmp(buf, "/add-model") == 0) {
        if (!arg || !*arg) {
            init_wizard(t);
        } else if (parse_inline_add_model(t, arg) != 0) {
            set_status(t, 1, "Usage: /add-model <provider> <model_id> [alias=x] [url=...] [stream=0|1] [tools=0|1]");
        }
        return 0;
    }
    if (strcmp(buf, "/add-provider") == 0) {
        if (!arg || !*arg || parse_inline_add_provider(t, arg) != 0) {
            set_status(t, 1, "Usage: /add-provider <id> <chat_url> [env=VAR] [models_url=URL]");
        }
        return 0;
    }
    if (strcmp(buf, "/set-key") == 0) {
        if (!arg || !*arg) {
            set_status(t, 1, "Usage: /set-key <provider_id> <api_key_or_$ENV_VAR>");
            return 0;
        }
        char *sp = strchr(arg, ' ');
        if (!sp) {
            set_status(t, 1, "Usage: /set-key <provider_id> <api_key_or_$ENV_VAR>");
            return 0;
        }
        *sp++ = '\0';
        while (*sp == ' ') sp++;
        if (nya_ecosystem_set_api_key(t->app->eco, arg, sp) == 0) {
            set_status(t, 0, "Updated %s/api.json for '%s'", t->app->base_dir, arg);
        } else {
            set_status(t, 1, "Failed to update api.json");
        }
        return 0;
    }
    if (strcmp(buf, "/model") == 0 || strcmp(buf, "/models") == 0) {
        check_hot_reload(t, 0);
        if (strcmp(buf, "/models") == 0 && arg && strcmp(arg, "refresh") == 0) {
            char err[256];
            set_status(t, 0, "Refreshing live models from %s...", t->app->provider_id);
            render_frame(t);
            if (nya_catalog_refresh_provider(t->app->eco, t->app->provider_id, err, sizeof(err)) == 0) {
                set_status(t, 0, "Refreshed catalog (%zu total models)", t->app->eco->model_count);
            } else {
                set_status(t, 1, "Refresh failed: %s", err);
            }
            return 0;
        }
        if (arg && strcmp(arg, "add") == 0) {
            init_wizard(t);
            return 0;
        }
        if (!arg || !*arg) {
            t->modal = MODAL_MODEL;
            t->modal_filter[0] = '\0';
            t->modal_prov_idx = -1;
            t->modal_sel = 0;
            t->modal_scroll = 0;
        } else {
            const nya_model_cfg *m = nya_ecosystem_find_model(t->app->eco, arg, t->app->provider_id);
            if (m) {
                if (!nya_ecosystem_provider_has_auth(t->app->eco, m->provider_id)) {
                    set_status(t, 1, "Locked: no token for '%s' in %s/api.json (/set-key %s <token>)",
                               m->provider_id, t->app->base_dir, m->provider_id);
                    return 0;
                }
                switch_to_model(t, m->provider_id, m->id);
            } else {
                const char *colon = strchr(arg, ':');
                char pid[64];
                snprintf(pid, sizeof(pid), "%.63s", t->app->provider_id);
                const char *mid = arg;
                if (colon) {
                    size_t pl = (size_t)(colon - arg);
                    if (pl > 0 && pl < sizeof(pid)) {
                        memcpy(pid, arg, pl);
                        pid[pl] = '\0';
                        mid = colon + 1;
                    }
                }
                switch_to_model(t, pid, mid);
            }
        }
        return 0;
    }
    if (strcmp(buf, "/provider") == 0) {
        check_hot_reload(t, 0);
        if (!arg || !*arg) {
            set_status(t, 1, "Usage: /provider <provider_id>");
            return 0;
        }
        const nya_provider_cfg *p = nya_ecosystem_find_provider(t->app->eco, arg);
        if (!p) {
            set_status(t, 1, "Unknown provider '%s' (check %s/providers/ or /add-provider)",
                       arg, t->app->base_dir);
            return 0;
        }
        if (!nya_ecosystem_provider_has_auth(t->app->eco, p->id)) {
            set_status(t, 1, "Locked: no token for '%s' in %s/api.json (/set-key %s <token>)",
                       p->id, t->app->base_dir, p->id);
            return 0;
        }
        const char *m = first_model_for_provider(t->app->eco, p->id);
        switch_to_model(t, p->id, m ? m : t->app->model);
        return 0;
    }
    if (strcmp(buf, "/context") == 0 || strcmp(buf, "/ctx") == 0) {
        t->modal = MODAL_CONTEXT;
        t->ctx_raw_mode = (arg && strcmp(arg, "raw") == 0) ? 1 : 0;
        t->modal_scroll = 0;
        return 0;
    }
    if (strcmp(buf, "/sessions") == 0) {
        open_sessions_modal(t);
        return 0;
    }
    if (strcmp(buf, "/new") == 0 || strcmp(buf, "/clear") == 0) {
        nya_session_new(t->app->session, t->app->base_dir, NULL,
                        t->app->provider_id, t->app->model,
                        t->app->session->system_prompt);
        t->scroll_off = 0;
        set_status(t, 0, "Started new transparent session: %s", t->app->session->jsonl_path);
        return 0;
    }
    if (strcmp(buf, "/fork") == 0) {
        nya_session forked;
        nya_session_init(&forked, t->app->base_dir);
        if (nya_session_fork(t->app->session, &forked, (arg && *arg) ? arg : NULL) == 0) {
            nya_session_free(t->app->session);
            *t->app->session = forked;
            set_status(t, 0, "Forked context to %s", t->app->session->jsonl_path);
        } else {
            nya_session_free(&forked);
            set_status(t, 1, "Failed to fork session");
        }
        return 0;
    }
    if (strcmp(buf, "/rewind") == 0) {
        if (!arg || !*arg) {
            set_status(t, 1, "Usage: /rewind <keep_message_count>");
            return 0;
        }
        size_t keep = (size_t)atoi(arg);
        if (nya_session_rewind(t->app->session, keep) == 0) {
            set_status(t, 0, "Rewound context to %zu messages", keep);
        } else {
            set_status(t, 1, "Invalid rewind count (0..%zu)", t->app->session->msg_count);
        }
        return 0;
    }
    if (strcmp(buf, "/export") == 0) {
        if (nya_session_export_md(t->app->session, (arg && *arg && strcmp(arg, "md") != 0) ? arg : NULL) == 0) {
            set_status(t, 0, "Exported Markdown transcript to %s", t->app->session->md_path);
        } else {
            set_status(t, 1, "Export failed");
        }
        return 0;
    }
    if (strcmp(buf, "/attach") == 0) {
        if (!arg || !*arg) {
            set_status(t, 1, "Usage: /attach <image.png|jpg|webp>");
            return 0;
        }
        if (access(arg, R_OK) != 0) {
            set_status(t, 1, "Cannot read image '%s'", arg);
            return 0;
        }
        snprintf(t->app->attached_image, sizeof(t->app->attached_image), "%.511s", arg);
        set_status(t, 0, "Attached image: %s", arg);
        return 0;
    }
    if (strcmp(buf, "/detach") == 0) {
        t->app->attached_image[0] = '\0';
        set_status(t, 0, "Cleared image attachment");
        return 0;
    }
    if (strcmp(buf, "/system") == 0) {
        if (!arg || !*arg) {
            set_status(t, 0, "System (%s): %.200s",
                       t->app->eco->instructions_path,
                       t->app->session->system_prompt ? t->app->session->system_prompt : "(none)");
        } else if (strcmp(arg, "reset") == 0) {
            t->app->system_overridden = 0;
            nya_ecosystem_load(t->app->eco, t->app->base_dir);
            nya_session_set_system_prompt(t->app->session, t->app->eco->default_instructions);
            set_status(t, 0, "Reset system prompt from %s", t->app->eco->instructions_path);
        } else {
            t->app->system_overridden = 1;
            nya_session_set_system_prompt(t->app->session, arg);
            set_status(t, 0, "Overrode session system prompt (/system reset to use instructions.md)");
        }
        return 0;
    }
    if (strcmp(buf, "/stream") == 0) {
        t->app->stream = !t->app->stream;
        set_status(t, 0, "Global streaming: %s", t->app->stream ? "on" : "off");
        return 0;
    }
    if (strcmp(buf, "/tools") == 0) {
        t->app->tools_enabled = !t->app->tools_enabled;
        set_status(t, 0, "Global tools: %s", t->app->tools_enabled ? "on" : "off");
        return 0;
    }
    if (strcmp(buf, "/reasoning") == 0) {
        t->app->reasoning_enabled = !t->app->reasoning_enabled;
        t->app->show_reasoning = t->app->reasoning_enabled;
        set_status(t, 0, "Global reasoning: %s", t->app->reasoning_enabled ? "on" : "off");
        return 0;
    }
    if (strcmp(buf, "/auto") == 0) {
        t->app->auto_approve = !t->app->auto_approve;
        set_status(t, 0, "Tool auto-approve: %s", t->app->auto_approve ? "on" : "off");
        return 0;
    }
    if (strcmp(buf, "/swarm") == 0) {
        if (!arg || !*arg) {
            set_status(t, 1, "Usage: /swarm <prompt to send across configured providers>");
            return 0;
        }
        run_swarm_query(t, arg);
        return 0;
    }
    set_status(t, 1, "Unknown command '%s' — try /help", buf);
    return 0;
}

static void autocomplete_input(tui_ctx *t) {
    static const char *cmds[] = {
        "/model ", "/models ", "/add-model", "/add-provider ", "/set-key ",
        "/config", "/reload", "/provider ", "/context", "/sessions",
        "/new", "/fork ", "/rewind ", "/export md", "/attach ", "/detach",
        "/swarm ", "/system ", "/stream", "/tools", "/reasoning", "/auto", "/help", "/quit",
        NULL
    };
    if (t->input[0] != '/') return;
    for (int i = 0; cmds[i]; i++) {
        if (strncmp(cmds[i], t->input, t->in_len) == 0) {
            snprintf(t->input, sizeof(t->input), "%s", cmds[i]);
            t->in_len = strlen(t->input);
            t->in_cur = t->in_len;
            return;
        }
    }
}

static void submit_input(tui_ctx *t, int *should_quit) {
    t->input[t->in_len] = '\0';
    if (t->in_len == 0) return;

    if (t->hist_count < 64) {
        t->history[t->hist_count++] = nya_strdup(t->input);
    }
    t->hist_pos = (int)t->hist_count;

    char submitted[4096];
    snprintf(submitted, sizeof(submitted), "%s", t->input);
    t->in_len = 0;
    t->in_cur = 0;
    t->input[0] = '\0';
    t->status_note[0] = '\0';

    if (submitted[0] == '/') {
        if (handle_slash_command(t, submitted)) *should_quit = 1;
        return;
    }

    check_hot_reload(t, 0);

    nya_msg umsg;
    memset(&umsg, 0, sizeof(umsg));
    umsg.role = NYA_ROLE_USER;
    umsg.provider = "user";
    umsg.model = "local";
    umsg.content = submitted;
    if (t->app->attached_image[0]) {
        umsg.image_path = t->app->attached_image;
        umsg.image_mime = (char *)nya_guess_image_mime(t->app->attached_image);
    }
    nya_session_add_msg(t->app->session, &umsg);
    t->app->attached_image[0] = '\0';

    t->is_streaming = 1;
    t->auto_follow = 1;
    nya_buf_clear(&t->stream_content);
    nya_buf_clear(&t->stream_reasoning);
    t->stream_tool_note[0] = '\0';
    render_frame(t);

    nya_chat_opts opts = {
        .stream = t->app->stream,
        .reasoning = t->app->reasoning_enabled,
        .tools_enabled = t->app->tools_enabled,
        .temperature = -1.0,
        .max_tokens = 0,
        .tools_schema_json = NULL,
        .on_delta = tui_on_delta,
        .on_cancel_poll = tui_on_cancel_poll,
        .userdata = t
    };
    char err[512];
    int rc = nya_agent_run_turn(t->app->eco, t->app->session, t->app->provider_id, t->app->model,
                                &opts, t->app->auto_approve, tui_confirm_tool, tui_tool_event,
                                err, sizeof(err));
    t->is_streaming = 0;
    if (rc != 0 && err[0]) {
        set_status(t, 1, "%.300s", err);
    } else {
        set_status(t, 0, "Saved turn to %s (%zu msgs)",
                   t->app->session->jsonl_path, t->app->session->msg_count);
    }
}

static void wiz_append_char(char *buf, size_t cap, int k) {
    size_t l = strlen(buf);
    if (k == KEY_BACKSPACE) {
        if (l > 0) buf[l - 1] = '\0';
    } else if (k >= 32 && k < 127 && l + 1 < cap) {
        buf[l] = (char)k;
        buf[l + 1] = '\0';
    }
}

static void handle_modal_key(tui_ctx *t, int k) {
    if (k == KEY_ESC || k == 3) {
        t->modal = MODAL_NONE;
        return;
    }
    if (t->modal == MODAL_HELP) {
        if (k == KEY_ENTER || k == 'q') t->modal = MODAL_NONE;
        return;
    }
    if (t->modal == MODAL_CONFIG) {
        if (k == KEY_UP || k == 'k' || k == KEY_MOUSE_UP) {
            if (t->modal_scroll > 0) t->modal_scroll--;
        } else if (k == KEY_DOWN || k == 'j' || k == KEY_MOUSE_DOWN) {
            t->modal_scroll++;
        } else if (k == 'r' || k == 'R') {
            nya_ecosystem_load(t->app->eco, t->app->base_dir);
            if (!t->app->system_overridden) {
                nya_session_set_system_prompt(t->app->session, t->app->eco->default_instructions);
            }
            set_status(t, 0, "Hot-reloaded %s", t->app->base_dir);
        }
        return;
    }
    if (t->modal == MODAL_ADD_MODEL) {
        if (k == KEY_UP) {
            if (t->wiz_field > 0) t->wiz_field--;
        } else if (k == KEY_DOWN || k == KEY_TAB) {
            t->wiz_field = (t->wiz_field + 1) % 9;
        } else if (k == KEY_ENTER || (k == ' ' && t->wiz_field >= 4)) {
            if (t->wiz_field == 4) t->wiz_stream = !t->wiz_stream;
            else if (t->wiz_field == 5) t->wiz_tools = !t->wiz_tools;
            else if (t->wiz_field == 6) t->wiz_reasoning = !t->wiz_reasoning;
            else if (t->wiz_field == 7) t->wiz_vision = !t->wiz_vision;
            else if (t->wiz_field == 8 || (k == KEY_ENTER && t->wiz_id[0] && t->wiz_prov[0])) {
                if (!t->wiz_prov[0] || !t->wiz_id[0]) {
                    set_status(t, 1, "Provider ID and Model ID are required");
                } else {
                    const nya_provider_cfg *pc = nya_ecosystem_find_provider(t->app->eco, t->wiz_prov);
                    nya_model_cfg mc;
                    memset(&mc, 0, sizeof(mc));
                    snprintf(mc.provider_id, sizeof(mc.provider_id), "%.63s", t->wiz_prov);
                    snprintf(mc.id, sizeof(mc.id), "%.127s", t->wiz_id);
                    snprintf(mc.name, sizeof(mc.name), "%.127s", t->wiz_id);
                    snprintf(mc.alias, sizeof(mc.alias), "%.63s", t->wiz_alias);
                    snprintf(mc.chat_url, sizeof(mc.chat_url), "%.511s", t->wiz_url);
                    mc.stream = t->wiz_stream;
                    mc.tools = t->wiz_tools;
                    mc.reasoning = t->wiz_reasoning;
                    mc.vision = t->wiz_vision;
                    snprintf(mc.reasoning_mode, sizeof(mc.reasoning_mode), "%.31s",
                             pc ? pc->reasoning_mode : "none");
                    snprintf(mc.reasoning_effort, sizeof(mc.reasoning_effort), "%.31s",
                             pc ? pc->reasoning_effort : "high");
                    mc.preserve_reasoning_details = pc ? pc->preserve_reasoning_details : 0;
                    mc.temperature = pc ? pc->default_temperature : -1.0;
                    mc.top_p = pc ? pc->default_top_p : -1.0;
                    mc.max_tokens = pc ? pc->default_max_tokens : 4096;
                    if (nya_ecosystem_save_model(t->app->eco, &mc, NULL) == 0) {
                        switch_to_model(t, mc.provider_id, mc.id);
                        t->modal = MODAL_NONE;
                    } else {
                        set_status(t, 1, "Failed to save model JSON");
                    }
                }
            } else if (k == KEY_ENTER) {
                t->wiz_field = (t->wiz_field + 1) % 9;
            }
        } else {
            if (t->wiz_field == 0) wiz_append_char(t->wiz_prov, sizeof(t->wiz_prov), k);
            else if (t->wiz_field == 1) wiz_append_char(t->wiz_id, sizeof(t->wiz_id), k);
            else if (t->wiz_field == 2) wiz_append_char(t->wiz_alias, sizeof(t->wiz_alias), k);
            else if (t->wiz_field == 3) wiz_append_char(t->wiz_url, sizeof(t->wiz_url), k);
        }
        return;
    }
    if (t->modal == MODAL_MODEL) {
        size_t idxs[512];
        size_t cnt = collect_filtered_models(t, idxs, 512);
        if (k == KEY_UP || k == KEY_MOUSE_UP) {
            if (t->modal_sel > 0) t->modal_sel--;
        } else if (k == KEY_DOWN || k == KEY_MOUSE_DOWN) {
            if (t->modal_sel + 1 < (int)cnt) t->modal_sel++;
        } else if (k == KEY_TAB) {
            t->modal_prov_idx++;
            if (t->modal_prov_idx >= (int)t->app->eco->provider_count) t->modal_prov_idx = -1;
            t->modal_sel = 0;
            t->modal_scroll = 0;
        } else if (k == 1) { /* Ctrl+A add model wizard */
            init_wizard(t);
        } else if (k == 19 || k == 20) { /* Ctrl+S toggle stream, Ctrl+T toggle tools */
            if (cnt > 0 && t->modal_sel < (int)cnt) {
                nya_model_cfg m = t->app->eco->models[idxs[t->modal_sel]];
                if (k == 19) m.stream = !m.stream;
                else m.tools = !m.tools;
                nya_ecosystem_save_model(t->app->eco, &m, m.source_file);
                set_status(t, 0, "Updated %s (%s) -> saved to %s",
                           m.id, k == 19 ? (m.stream ? "stream:on" : "stream:off")
                                         : (m.tools ? "tools:on" : "tools:off"),
                           m.source_file);
            }
        } else if (k == 18) { /* Ctrl+R refresh live API models */
            const char *target = (t->modal_prov_idx >= 0 &&
                                  (size_t)t->modal_prov_idx < t->app->eco->provider_count)
                                     ? t->app->eco->providers[t->modal_prov_idx].id
                                     : t->app->provider_id;
            char err[256];
            if (nya_catalog_refresh_provider(t->app->eco, target, err, sizeof(err)) == 0) {
                set_status(t, 0, "Fetched live %s models (%zu total)", target, t->app->eco->model_count);
            } else {
                set_status(t, 1, "Refresh failed: %s", err);
            }
        } else if (k == KEY_ENTER) {
            if (cnt > 0 && t->modal_sel < (int)cnt) {
                const nya_model_cfg *m = &t->app->eco->models[idxs[t->modal_sel]];
                if (!nya_ecosystem_provider_has_auth(t->app->eco, m->provider_id)) {
                    set_status(t, 1, "Locked: no token for '%s' in %s/api.json (/set-key %s <token>)",
                               m->provider_id, t->app->base_dir, m->provider_id);
                    return;
                }
                switch_to_model(t, m->provider_id, m->id);
            }
            t->modal = MODAL_NONE;
        } else if (k == KEY_BACKSPACE) {
            size_t fl = strlen(t->modal_filter);
            if (fl > 0) t->modal_filter[fl - 1] = '\0';
            t->modal_sel = 0;
            t->modal_scroll = 0;
        } else if (k >= 32 && k < 127) {
            size_t fl = strlen(t->modal_filter);
            if (fl + 1 < sizeof(t->modal_filter)) {
                t->modal_filter[fl] = (char)k;
                t->modal_filter[fl + 1] = '\0';
                t->modal_sel = 0;
                t->modal_scroll = 0;
            }
        }
        return;
    }
    if (t->modal == MODAL_CONTEXT) {
        if (k == KEY_UP || k == 'k' || k == KEY_MOUSE_UP) {
            if (t->modal_scroll > 0) t->modal_scroll--;
        } else if (k == KEY_DOWN || k == 'j' || k == KEY_MOUSE_DOWN) {
            t->modal_scroll++;
        } else if (k == KEY_PGUP) {
            t->modal_scroll -= 10;
            if (t->modal_scroll < 0) t->modal_scroll = 0;
        } else if (k == KEY_PGDN) {
            t->modal_scroll += 10;
        } else if (k == 'v' || k == 'V') {
            t->ctx_raw_mode = !t->ctx_raw_mode;
            t->modal_scroll = 0;
        } else if (k == 'm' || k == 'M') {
            if (nya_session_export_md(t->app->session, NULL) == 0) {
                set_status(t, 0, "Exported Markdown to %s", t->app->session->md_path);
            }
            t->modal = MODAL_NONE;
        }
        return;
    }
    if (t->modal == MODAL_SESSIONS) {
        if (k == KEY_UP || k == KEY_MOUSE_UP) {
            if (t->modal_sel > 0) t->modal_sel--;
        } else if (k == KEY_DOWN || k == KEY_MOUSE_DOWN) {
            if (t->modal_sel + 1 < (int)t->sess_count) t->modal_sel++;
        } else if (k == 'n' || k == 'N') {
            nya_session_new(t->app->session, t->app->base_dir, NULL,
                            t->app->provider_id, t->app->model,
                            t->app->session->system_prompt);
            t->scroll_off = 0;
            t->modal = MODAL_NONE;
            set_status(t, 0, "New session: %s", t->app->session->jsonl_path);
        } else if (k == KEY_ENTER) {
            if (t->sess_count > 0 && t->modal_sel < (int)t->sess_count) {
                const nya_session_info *si = &t->sess_list[t->modal_sel];
                if (nya_session_load(t->app->session, t->app->base_dir, si->jsonl_path) == 0) {
                    if (t->app->session->active_provider[0]) {
                        snprintf(t->app->provider_id, sizeof(t->app->provider_id), "%.63s",
                                 t->app->session->active_provider);
                    }
                    if (t->app->session->active_model[0]) {
                        snprintf(t->app->model, sizeof(t->app->model), "%.127s",
                                 t->app->session->active_model);
                    }
                    t->scroll_off = 0;
                    t->auto_follow = 1;
                    set_status(t, 0, "Loaded session %s (%zu msgs)",
                               si->session_id, t->app->session->msg_count);
                }
            }
            t->modal = MODAL_NONE;
        }
    }
}

int nya_tui_run(nya_app_state *app) {
    tui_ctx t;
    memset(&t, 0, sizeof(t));
    t.app = app;
    t.auto_follow = 1;
    t.modal_prov_idx = -1;
    nya_buf_init(&t.stream_content);
    nya_buf_init(&t.stream_reasoning);

    signal(SIGWINCH, on_sigwinch);
    if (enable_raw_mode(&t) != 0) return -1;

    render_frame(&t);
    int should_quit = 0;
    while (!should_quit) {
        if (g_winch) {
            g_winch = 0;
            render_frame(&t);
        }
        int k = read_key_timeout(100);
        if (k == KEY_NONE) continue;

        if (t.modal != MODAL_NONE) {
            handle_modal_key(&t, k);
            render_frame(&t);
            continue;
        }

        if (k == 4 && t.in_len == 0) {
            should_quit = 1;
        } else if (k == 3) {
            t.in_len = 0;
            t.in_cur = 0;
            t.input[0] = '\0';
            set_status(&t, 0, "Cleared input (Ctrl+D or /quit to exit)");
        } else if (k == 15) { /* Ctrl+O */
            check_hot_reload(&t, 1);
            t.modal = MODAL_MODEL;
            t.modal_filter[0] = '\0';
            t.modal_prov_idx = -1;
            t.modal_sel = 0;
            t.modal_scroll = 0;
        } else if (k == KEY_PGUP || k == 21) {
            t.auto_follow = 0;
            t.scroll_off += 8;
        } else if (k == KEY_PGDN) {
            t.scroll_off -= 8;
            if (t.scroll_off <= 0) {
                t.scroll_off = 0;
                t.auto_follow = 1;
            }
        } else if (k == KEY_MOUSE_UP) {
            t.auto_follow = 0;
            t.scroll_off += 3;
        } else if (k == KEY_MOUSE_DOWN) {
            t.scroll_off -= 3;
            if (t.scroll_off <= 0) {
                t.scroll_off = 0;
                t.auto_follow = 1;
            }
        } else if (k == KEY_ENTER) {
            submit_input(&t, &should_quit);
        } else if (k == KEY_TAB) {
            autocomplete_input(&t);
        } else if (k == KEY_BACKSPACE) {
            if (t.in_cur > 0) {
                size_t prev = t.in_cur - 1;
                while (prev > 0 && (((unsigned char)t.input[prev] & 0xC0) == 0x80)) prev--;
                memmove(t.input + prev, t.input + t.in_cur, t.in_len - t.in_cur + 1);
                t.in_len -= (t.in_cur - prev);
                t.in_cur = prev;
            }
        } else if (k == KEY_DEL) {
            if (t.in_cur < t.in_len) {
                uint32_t cp = 0;
                size_t adv = utf8_next(t.input + t.in_cur, &cp);
                memmove(t.input + t.in_cur, t.input + t.in_cur + adv, t.in_len - t.in_cur - adv + 1);
                t.in_len -= adv;
            }
        } else if (k == KEY_LEFT) {
            if (t.in_cur > 0) {
                t.in_cur--;
                while (t.in_cur > 0 && (((unsigned char)t.input[t.in_cur] & 0xC0) == 0x80)) {
                    t.in_cur--;
                }
            }
        } else if (k == KEY_RIGHT) {
            if (t.in_cur < t.in_len) {
                uint32_t cp = 0;
                t.in_cur += utf8_next(t.input + t.in_cur, &cp);
            }
        } else if (k == KEY_HOME || k == 1) {
            t.in_cur = 0;
        } else if (k == KEY_END || k == 5) {
            t.in_cur = t.in_len;
        } else if (k == 11) {
            t.input[t.in_cur] = '\0';
            t.in_len = t.in_cur;
        } else if (k == KEY_UP) {
            if (t.hist_pos > 0) {
                t.hist_pos--;
                snprintf(t.input, sizeof(t.input), "%s", t.history[t.hist_pos]);
                t.in_len = strlen(t.input);
                t.in_cur = t.in_len;
            }
        } else if (k == KEY_DOWN) {
            if (t.hist_pos + 1 < (int)t.hist_count) {
                t.hist_pos++;
                snprintf(t.input, sizeof(t.input), "%s", t.history[t.hist_pos]);
                t.in_len = strlen(t.input);
                t.in_cur = t.in_len;
            } else {
                t.hist_pos = (int)t.hist_count;
                t.in_len = 0;
                t.in_cur = 0;
                t.input[0] = '\0';
            }
        } else if (k >= 32 && k < 256) {
            if (t.in_len + 1 < sizeof(t.input)) {
                memmove(t.input + t.in_cur + 1, t.input + t.in_cur, t.in_len - t.in_cur + 1);
                t.input[t.in_cur++] = (char)k;
                t.in_len++;
            }
        }
        render_frame(&t);
    }

    disable_raw_mode(&t);
    nya_session_list_free(t.sess_list);
    for (size_t i = 0; i < t.hist_count; i++) free(t.history[i]);
    nya_buf_free(&t.stream_content);
    nya_buf_free(&t.stream_reasoning);
    return 0;
}
