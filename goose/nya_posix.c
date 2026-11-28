#define _POSIX_C_SOURCE 200809L
#include "goose.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

typedef struct {
    const uint8_t *data;
    int64_t len;
} nya_slice;

static char *slice_to_cstr(nya_slice s) {
    size_t n = (s.len > 0 && s.data) ? (size_t)s.len : 0;
    char *p = (char *)malloc(n + 1);
    if (!p) return NULL;
    if (n > 0) memcpy(p, s.data, n);
    p[n] = '\0';
    return p;
}

/* ---- Terminal / TTY ---- */

static volatile sig_atomic_t g_winch = 0;
static struct termios g_orig_termios;
static int g_raw_active = 0;
static int g_atexit_registered = 0;

static void on_sigwinch(int sig) {
    (void)sig;
    g_winch = 1;
}

static void restore_term_atexit(void) {
    if (g_raw_active) {
        tcsetattr(STDIN_FILENO, TCSAFLUSH, &g_orig_termios);
        const char *seq = "\033[?1006l\033[?1000l\033[?25h\033[?1049l\033[0m";
        ssize_t unused = write(STDOUT_FILENO, seq, strlen(seq));
        (void)unused;
        g_raw_active = 0;
    }
}

int32_t posix_isatty(int32_t fd) {
    return isatty(fd) ? 1 : 0;
}

int32_t posix_enable_raw_mode(void) {
    if (tcgetattr(STDIN_FILENO, &g_orig_termios) != 0) return -1;
    g_raw_active = 1;
    if (!g_atexit_registered) {
        atexit(restore_term_atexit);
        g_atexit_registered = 1;
    }
    signal(SIGWINCH, on_sigwinch);

    struct termios raw = g_orig_termios;
    raw.c_iflag &= (tcflag_t)~(BRKINT | ICRNL | INPCK | ISTRIP | IXON);
    raw.c_oflag &= (tcflag_t)~(OPOST);
    raw.c_cflag |= (tcflag_t)(CS8);
    raw.c_lflag &= (tcflag_t)~(ECHO | ICANON | IEXTEN | ISIG);
    raw.c_cc[VMIN] = 0;
    raw.c_cc[VTIME] = 1;
    if (tcsetattr(STDIN_FILENO, TCSAFLUSH, &raw) != 0) {
        g_raw_active = 0;
        return -1;
    }
    const char *enter = "\033[?1049h\033[?1000h\033[?1006h\033[?25h";
    ssize_t unused = write(STDOUT_FILENO, enter, strlen(enter));
    (void)unused;
    return 0;
}

void posix_disable_raw_mode(void) {
    restore_term_atexit();
}

void posix_winsize(int32_t *rows, int32_t *cols) {
    struct winsize ws;
    if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) == 0 && ws.ws_row > 8 && ws.ws_col > 20) {
        *rows = (int32_t)ws.ws_row;
        *cols = (int32_t)ws.ws_col;
    } else {
        *rows = 24;
        *cols = 80;
    }
}

int32_t posix_poll_sigwinch(void) {
    if (g_winch) {
        g_winch = 0;
        return 1;
    }
    return 0;
}

int32_t posix_read_stdin_byte_timeout(int32_t timeout_ms) {
    struct pollfd pfd;
    pfd.fd = STDIN_FILENO;
    pfd.events = POLLIN;
    pfd.revents = 0;
    int pr = poll(&pfd, 1, timeout_ms);
    if (pr <= 0) return -1;
    unsigned char c = 0;
    if (read(STDIN_FILENO, &c, 1) != 1) return -1;
    return (int32_t)c;
}

void posix_write_stdout_raw(nya_slice data) {
    if (!data.data || data.len <= 0) return;
    size_t sent = 0;
    size_t total = (size_t)data.len;
    while (sent < total) {
        ssize_t w = write(STDOUT_FILENO, data.data + sent, total - sent);
        if (w > 0) sent += (size_t)w;
        else if (w < 0 && errno == EINTR) continue;
        else break;
    }
}

/* ---- Environment, Time, File Stat ---- */

int32_t posix_setenv(nya_slice key, nya_slice val, int32_t overwrite) {
    char *k = slice_to_cstr(key);
    char *v = slice_to_cstr(val);
    int rc = -1;
    if (k && v) rc = setenv(k, v, overwrite);
    free(k);
    free(v);
    return (int32_t)rc;
}

int32_t posix_unsetenv(nya_slice key) {
    char *k = slice_to_cstr(key);
    int rc = -1;
    if (k) rc = unsetenv(k);
    free(k);
    return (int32_t)rc;
}

void posix_now_iso(gs_rref out) {
    time_t t = time(NULL);
    struct tm tm_buf;
    localtime_r(&t, &tm_buf);
    char buf[32];
    size_t n = strftime(buf, sizeof(buf), "%Y-%m-%dT%H:%M:%S", &tm_buf);
    gs_bld_append(out, buf, (int64_t)n);
}

void posix_now_stamp(gs_rref out) {
    time_t t = time(NULL);
    struct tm tm_buf;
    localtime_r(&t, &tm_buf);
    char buf[32];
    size_t n = strftime(buf, sizeof(buf), "%Y%m%d-%H%M%S", &tm_buf);
    gs_bld_append(out, buf, (int64_t)n);
}

int32_t posix_file_stat(nya_slice path, int64_t *mtime_sec, int64_t *size_bytes,
                        int32_t *is_dir, int32_t *is_reg, int32_t *is_link) {
    char *p = slice_to_cstr(path);
    if (!p) return -1;
    struct stat st;
    int rc = lstat(p, &st);
    free(p);
    if (rc != 0) return -1;
    *mtime_sec = (int64_t)st.st_mtime;
    *size_bytes = (int64_t)st.st_size;
    *is_dir = S_ISDIR(st.st_mode) ? 1 : 0;
    *is_reg = S_ISREG(st.st_mode) ? 1 : 0;
    *is_link = S_ISLNK(st.st_mode) ? 1 : 0;
    return 0;
}

int32_t posix_access_read(nya_slice path) {
    char *p = slice_to_cstr(path);
    if (!p) return 0;
    int ok = (access(p, R_OK) == 0) ? 1 : 0;
    free(p);
    return ok;
}

int32_t posix_mkdtemp(nya_slice prefix, gs_rref out) {
    char *p = slice_to_cstr(prefix);
    if (!p) return -1;
    size_t n = strlen(p);
    char *tmpl = (char *)malloc(n + 7);
    if (!tmpl) {
        free(p);
        return -1;
    }
    memcpy(tmpl, p, n);
    memcpy(tmpl + n, "XXXXXX", 7);
    free(p);
    if (!mkdtemp(tmpl)) {
        free(tmpl);
        return -1;
    }
    gs_bld_append(out, tmpl, (int64_t)strlen(tmpl));
    free(tmpl);
    return 0;
}

/* ---- Shell Subprocess ---- */

int32_t posix_run_shell(nya_slice cmd, gs_rref out) {
    char *c = slice_to_cstr(cmd);
    if (!c) return -1;

    int pfd[2];
    if (pipe(pfd) != 0) {
        free(c);
        const char *msg = "error: pipe failed";
        gs_bld_append(out, msg, (int64_t)strlen(msg));
        return -1;
    }
    pid_t pid = fork();
    if (pid < 0) {
        close(pfd[0]);
        close(pfd[1]);
        free(c);
        const char *msg = "error: fork failed";
        gs_bld_append(out, msg, (int64_t)strlen(msg));
        return -1;
    }
    if (pid == 0) {
        dup2(pfd[1], STDOUT_FILENO);
        dup2(pfd[1], STDERR_FILENO);
        close(pfd[0]);
        close(pfd[1]);
        char *argv[] = {"sh", "-c", c, NULL};
        execvp("sh", argv);
        _exit(127);
    }
    free(c);
    close(pfd[1]);
    char tmp[2048];
    size_t total = 0;
    ssize_t r;
    while ((r = read(pfd[0], tmp, sizeof(tmp))) > 0) {
        if (total + (size_t)r > 16384) {
            size_t take = 16384 - total;
            if (take > 0) gs_bld_append(out, tmp, (int64_t)take);
            const char *trunc = "\n... (output truncated at 16 KB)\n";
            gs_bld_append(out, trunc, (int64_t)strlen(trunc));
            break;
        }
        gs_bld_append(out, tmp, (int64_t)r);
        total += (size_t)r;
    }
    close(pfd[0]);
    int status = 0;
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
    return WIFEXITED(status) ? (int32_t)WEXITSTATUS(status) : -1;
}

/* ---- Streaming curl subprocess ---- */

typedef struct {
    int in_use;
    pid_t pid;
    char cfg_path[64];
    int in_fd;
    int out_fd;
    int err_fd;
    int in_open;
    int out_open;
    int err_open;
    char *req_body;
    size_t req_len;
    size_t req_sent;
    char *linebuf;
    size_t line_len;
    size_t line_cap;
    char *errbuf;
    size_t err_len;
    size_t err_cap;
    void (*old_sigpipe)(int);
} curl_slot;

#define MAX_CURL_SLOTS 16
static curl_slot g_curl_slots[MAX_CURL_SLOTS];

static void buf_push(char **buf, size_t *len, size_t *cap, const char *data, size_t n) {
    if (n == 0) return;
    if (*len + n + 1 > *cap) {
        size_t nc = *cap ? *cap * 2 : 4096;
        while (nc < *len + n + 1) nc *= 2;
        char *nb = (char *)realloc(*buf, nc);
        if (!nb) return;
        *buf = nb;
        *cap = nc;
    }
    memcpy(*buf + *len, data, n);
    *len += n;
    (*buf)[*len] = '\0';
}

static int set_nonblock(int fd) {
    int flags = fcntl(fd, F_GETFL, 0);
    if (flags < 0) return -1;
    return fcntl(fd, F_SETFL, flags | O_NONBLOCK);
}

int64_t posix_curl_start(nya_slice cfg_lines, nya_slice body, int32_t has_body) {
    int slot_idx = -1;
    for (int i = 0; i < MAX_CURL_SLOTS; i++) {
        if (!g_curl_slots[i].in_use) {
            slot_idx = i;
            break;
        }
    }
    if (slot_idx < 0) return -1;

    curl_slot *s = &g_curl_slots[slot_idx];
    memset(s, 0, sizeof(*s));
    snprintf(s->cfg_path, sizeof(s->cfg_path), "/tmp/nyaswarm_gcurl_XXXXXX");
    int cfg_fd = mkstemp(s->cfg_path);
    if (cfg_fd < 0) return -1;

    if (cfg_lines.data && cfg_lines.len > 0) {
        size_t written = 0;
        size_t total = (size_t)cfg_lines.len;
        while (written < total) {
            ssize_t w = write(cfg_fd, cfg_lines.data + written, total - written);
            if (w > 0) written += (size_t)w;
            else if (w < 0 && errno == EINTR) continue;
            else break;
        }
    }
    close(cfg_fd);

    int in_pipe[2] = {-1, -1};
    int out_pipe[2] = {-1, -1};
    int err_pipe[2] = {-1, -1};
    if (pipe(out_pipe) != 0 || pipe(err_pipe) != 0 || (has_body && pipe(in_pipe) != 0)) {
        if (in_pipe[0] >= 0) { close(in_pipe[0]); close(in_pipe[1]); }
        if (out_pipe[0] >= 0) { close(out_pipe[0]); close(out_pipe[1]); }
        if (err_pipe[0] >= 0) { close(err_pipe[0]); close(err_pipe[1]); }
        unlink(s->cfg_path);
        return -1;
    }

    pid_t pid = fork();
    if (pid < 0) {
        if (in_pipe[0] >= 0) { close(in_pipe[0]); close(in_pipe[1]); }
        close(out_pipe[0]); close(out_pipe[1]);
        close(err_pipe[0]); close(err_pipe[1]);
        unlink(s->cfg_path);
        return -1;
    }

    if (pid == 0) {
        if (has_body) {
            dup2(in_pipe[0], STDIN_FILENO);
            close(in_pipe[0]);
            close(in_pipe[1]);
        } else {
            int devnull = open("/dev/null", O_RDONLY);
            if (devnull >= 0) {
                dup2(devnull, STDIN_FILENO);
                close(devnull);
            }
        }
        dup2(out_pipe[1], STDOUT_FILENO);
        dup2(err_pipe[1], STDERR_FILENO);
        close(out_pipe[0]); close(out_pipe[1]);
        close(err_pipe[0]); close(err_pipe[1]);

        if (has_body) {
            char *argv[] = {
                "curl", "-sS", "--no-buffer", "--connect-timeout", "15",
                "-K", s->cfg_path, "--data-binary", "@-",
                "-w", "\n__NYA_HTTP_CODE__:%{http_code}\n", NULL
            };
            execvp("curl", argv);
        } else {
            char *argv[] = {
                "curl", "-sS", "--no-buffer", "--connect-timeout", "15",
                "-K", s->cfg_path,
                "-w", "\n__NYA_HTTP_CODE__:%{http_code}\n", NULL
            };
            execvp("curl", argv);
        }
        _exit(127);
    }

    if (has_body) close(in_pipe[0]);
    close(out_pipe[1]);
    close(err_pipe[1]);

    s->in_use = 1;
    s->pid = pid;
    s->in_fd = has_body ? in_pipe[1] : -1;
    s->out_fd = out_pipe[0];
    s->err_fd = err_pipe[0];
    s->out_open = 1;
    s->err_open = 1;
    if (has_body && body.len > 0 && body.data) {
        s->req_len = (size_t)body.len;
        s->req_body = (char *)malloc(s->req_len);
        if (s->req_body) memcpy(s->req_body, body.data, s->req_len);
        set_nonblock(s->in_fd);
        s->in_open = 1;
    } else if (has_body) {
        close(s->in_fd);
        s->in_fd = -1;
        s->in_open = 0;
    }
    set_nonblock(s->out_fd);
    set_nonblock(s->err_fd);
    s->old_sigpipe = signal(SIGPIPE, SIG_IGN);
    return (int64_t)slot_idx;
}

static int pop_line_from_slot(curl_slot *s, gs_rref out_line, int flush_tail) {
    if (!s->linebuf || s->line_len == 0) return 0;
    char *nl = (char *)memchr(s->linebuf, '\n', s->line_len);
    size_t linelen = 0;
    size_t consume = 0;
    if (nl) {
        linelen = (size_t)(nl - s->linebuf);
        consume = linelen + 1;
    } else if (flush_tail) {
        linelen = s->line_len;
        consume = s->line_len;
    } else {
        return 0;
    }
    size_t emit_len = linelen;
    if (emit_len > 0 && s->linebuf[emit_len - 1] == '\r') emit_len--;
    if (emit_len > 0) gs_bld_append(out_line, s->linebuf, (int64_t)emit_len);
    size_t rem = s->line_len - consume;
    if (rem > 0) memmove(s->linebuf, s->linebuf + consume, rem);
    s->line_len = rem;
    s->linebuf[rem] = '\0';
    return 1;
}

int32_t posix_curl_poll(int64_t handle, int32_t timeout_ms, gs_rref out_line, gs_rref out_raw) {
    if (handle < 0 || handle >= MAX_CURL_SLOTS || !g_curl_slots[handle].in_use) return -1;
    curl_slot *s = &g_curl_slots[handle];

    if (pop_line_from_slot(s, out_line, 0)) return 1;
    if (!s->out_open && !s->err_open && !s->in_open) {
        if (pop_line_from_slot(s, out_line, 1)) return 1;
        return 2;
    }

    struct pollfd pfds[3];
    int nfds = 0;
    int idx_in = -1, idx_out = -1, idx_err = -1;
    if (s->in_open) {
        idx_in = nfds;
        pfds[nfds].fd = s->in_fd;
        pfds[nfds].events = POLLOUT;
        pfds[nfds].revents = 0;
        nfds++;
    }
    if (s->out_open) {
        idx_out = nfds;
        pfds[nfds].fd = s->out_fd;
        pfds[nfds].events = POLLIN;
        pfds[nfds].revents = 0;
        nfds++;
    }
    if (s->err_open) {
        idx_err = nfds;
        pfds[nfds].fd = s->err_fd;
        pfds[nfds].events = POLLIN;
        pfds[nfds].revents = 0;
        nfds++;
    }

    int pr = poll(pfds, (nfds_t)nfds, timeout_ms);
    if (pr < 0) {
        if (errno == EINTR) return 0;
        return -1;
    }

    if (idx_in >= 0 && (pfds[idx_in].revents & (POLLOUT | POLLERR | POLLHUP))) {
        if (pfds[idx_in].revents & POLLERR) {
            close(s->in_fd);
            s->in_open = 0;
        } else {
            ssize_t w = write(s->in_fd, s->req_body + s->req_sent, s->req_len - s->req_sent);
            if (w > 0) {
                s->req_sent += (size_t)w;
                if (s->req_sent >= s->req_len) {
                    close(s->in_fd);
                    s->in_open = 0;
                }
            } else if (w < 0 && errno != EAGAIN && errno != EWOULDBLOCK) {
                close(s->in_fd);
                s->in_open = 0;
            }
        }
    }

    if (idx_out >= 0 && (pfds[idx_out].revents & (POLLIN | POLLHUP | POLLERR))) {
        char tmp[4096];
        for (;;) {
            ssize_t r = read(s->out_fd, tmp, sizeof(tmp));
            if (r > 0) {
                gs_bld_append(out_raw, tmp, (int64_t)r);
                buf_push(&s->linebuf, &s->line_len, &s->line_cap, tmp, (size_t)r);
            } else if (r == 0) {
                close(s->out_fd);
                s->out_open = 0;
                break;
            } else {
                if (errno == EAGAIN || errno == EWOULDBLOCK) break;
                close(s->out_fd);
                s->out_open = 0;
                break;
            }
        }
    }

    if (idx_err >= 0 && (pfds[idx_err].revents & (POLLIN | POLLHUP | POLLERR))) {
        char tmp[1024];
        for (;;) {
            ssize_t r = read(s->err_fd, tmp, sizeof(tmp));
            if (r > 0) {
                buf_push(&s->errbuf, &s->err_len, &s->err_cap, tmp, (size_t)r);
            } else if (r == 0) {
                close(s->err_fd);
                s->err_open = 0;
                break;
            } else {
                if (errno == EAGAIN || errno == EWOULDBLOCK) break;
                close(s->err_fd);
                s->err_open = 0;
                break;
            }
        }
    }

    if (pop_line_from_slot(s, out_line, 0)) return 1;
    if (!s->out_open && !s->err_open && !s->in_open) {
        if (pop_line_from_slot(s, out_line, 1)) return 1;
        return 2;
    }
    return 0;
}

void posix_curl_cancel(int64_t handle) {
    if (handle < 0 || handle >= MAX_CURL_SLOTS || !g_curl_slots[handle].in_use) return;
    kill(g_curl_slots[handle].pid, SIGTERM);
}

int32_t posix_curl_finish(int64_t handle, gs_rref err_out) {
    if (handle < 0 || handle >= MAX_CURL_SLOTS || !g_curl_slots[handle].in_use) return -1;
    curl_slot *s = &g_curl_slots[handle];

    if (s->in_open) close(s->in_fd);
    if (s->out_open) close(s->out_fd);
    if (s->err_open) close(s->err_fd);
    signal(SIGPIPE, s->old_sigpipe);

    int status = 0;
    while (waitpid(s->pid, &status, 0) < 0 && errno == EINTR) {}
    unlink(s->cfg_path);

    int32_t exit_code = WIFEXITED(status) ? (int32_t)WEXITSTATUS(status) : -1;
    if (exit_code == 127) {
        const char *msg = "curl binary not found in PATH";
        gs_bld_append(err_out, msg, (int64_t)strlen(msg));
    } else if (s->errbuf && s->err_len > 0) {
        gs_bld_append(err_out, s->errbuf, (int64_t)s->err_len);
    }

    free(s->req_body);
    free(s->linebuf);
    free(s->errbuf);
    memset(s, 0, sizeof(*s));
    return exit_code;
}
