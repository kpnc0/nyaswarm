#define _POSIX_C_SOURCE 200809L
#include "nya_provider.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

static void write_cfg_escaped(FILE *f, const char *key, const char *val) {
    fprintf(f, "%s = \"", key);
    for (const char *p = val; p && *p; p++) {
        if (*p == '\\' || *p == '"') fputc('\\', f);
        if (*p == '\n' || *p == '\r') continue;
        fputc(*p, f);
    }
    fprintf(f, "\"\n");
}

static int set_nonblock(int fd) {
    int flags = fcntl(fd, F_GETFL, 0);
    if (flags < 0) return -1;
    return fcntl(fd, F_SETFL, flags | O_NONBLOCK);
}

void nya_http_result_free(nya_http_result *res) {
    if (!res) return;
    nya_buf_free(&res->body);
    memset(res, 0, sizeof(*res));
}

static void emit_complete_lines(nya_buf *linebuf, nya_http_line_cb on_line, void *userdata,
                                int *http_status_out) {
    if (!linebuf->data || linebuf->len == 0) return;
    size_t start = 0;
    for (size_t i = 0; i < linebuf->len; i++) {
        if (linebuf->data[i] == '\n') {
            size_t linelen = i - start;
            if (linelen > 0 && linebuf->data[start + linelen - 1] == '\r') linelen--;
            char saved = linebuf->data[start + linelen];
            linebuf->data[start + linelen] = '\0';
            const char *line = linebuf->data + start;
            if (strncmp(line, "__NYA_HTTP_CODE__:", 18) == 0) {
                *http_status_out = atoi(line + 18);
            } else if (on_line) {
                on_line(line, linelen, userdata);
            }
            linebuf->data[start + linelen] = saved;
            start = i + 1;
        }
    }
    if (start > 0) {
        size_t rem = linebuf->len - start;
        if (rem > 0) memmove(linebuf->data, linebuf->data + start, rem);
        linebuf->len = rem;
        linebuf->data[rem] = '\0';
    }
}

int nya_http_request(const char *method, const char *url,
                     const char *auth_header, const char *auth_value,
                     const nya_provider_cfg *extra_prov,
                     const char *accept_hdr, const char *req_body, size_t req_len,
                     nya_http_line_cb on_line, void *line_userdata,
                     nya_cancel_cb on_cancel, void *cancel_userdata,
                     nya_http_result *res) {
    if (!url || !res) return -1;
    memset(res, 0, sizeof(*res));
    nya_buf_init(&res->body);

    char cfg_path[] = "/tmp/nyaswarm_curl_XXXXXX";
    int cfg_fd = mkstemp(cfg_path);
    if (cfg_fd < 0) {
        snprintf(res->error, sizeof(res->error), "mkstemp failed: %s", strerror(errno));
        return -1;
    }
    FILE *cfg_f = fdopen(cfg_fd, "w");
    if (!cfg_f) {
        close(cfg_fd);
        unlink(cfg_path);
        snprintf(res->error, sizeof(res->error), "fdopen failed");
        return -1;
    }
    write_cfg_escaped(cfg_f, "url", url);
    write_cfg_escaped(cfg_f, "request", method ? method : "GET");
    if (auth_header && auth_header[0] && auth_value && auth_value[0]) {
        nya_buf auth;
        nya_buf_init(&auth);
        nya_buf_appendf(&auth, "%s: %s", auth_header, auth_value);
        write_cfg_escaped(cfg_f, "header", auth.data);
        nya_buf_free(&auth);
    }
    write_cfg_escaped(cfg_f, "header", "Content-Type: application/json");
    if (accept_hdr && accept_hdr[0]) {
        nya_buf acc;
        nya_buf_init(&acc);
        nya_buf_appendf(&acc, "Accept: %s", accept_hdr);
        write_cfg_escaped(cfg_f, "header", acc.data);
        nya_buf_free(&acc);
    }
    if (extra_prov) {
        for (size_t i = 0; i < extra_prov->extra_header_count; i++) {
            if (extra_prov->extra_header_keys[i] && extra_prov->extra_header_vals[i]) {
                nya_buf eh;
                nya_buf_init(&eh);
                nya_buf_appendf(&eh, "%s: %s",
                                extra_prov->extra_header_keys[i],
                                extra_prov->extra_header_vals[i]);
                write_cfg_escaped(cfg_f, "header", eh.data);
                nya_buf_free(&eh);
            }
        }
    }
    fclose(cfg_f);

    int in_pipe[2] = {-1, -1};
    int out_pipe[2] = {-1, -1};
    int err_pipe[2] = {-1, -1};
    if (pipe(out_pipe) != 0 || pipe(err_pipe) != 0 || (req_body && pipe(in_pipe) != 0)) {
        if (in_pipe[0] >= 0) { close(in_pipe[0]); close(in_pipe[1]); }
        if (out_pipe[0] >= 0) { close(out_pipe[0]); close(out_pipe[1]); }
        if (err_pipe[0] >= 0) { close(err_pipe[0]); close(err_pipe[1]); }
        unlink(cfg_path);
        snprintf(res->error, sizeof(res->error), "pipe failed: %s", strerror(errno));
        return -1;
    }

    pid_t pid = fork();
    if (pid < 0) {
        if (in_pipe[0] >= 0) { close(in_pipe[0]); close(in_pipe[1]); }
        close(out_pipe[0]); close(out_pipe[1]);
        close(err_pipe[0]); close(err_pipe[1]);
        unlink(cfg_path);
        snprintf(res->error, sizeof(res->error), "fork failed: %s", strerror(errno));
        return -1;
    }

    if (pid == 0) {
        if (req_body) {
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

        if (req_body) {
            char *argv[] = {
                "curl", "-sS", "--no-buffer", "--connect-timeout", "15",
                "-K", cfg_path, "--data-binary", "@-",
                "-w", "\n__NYA_HTTP_CODE__:%{http_code}\n", NULL
            };
            execvp("curl", argv);
        } else {
            char *argv[] = {
                "curl", "-sS", "--no-buffer", "--connect-timeout", "15",
                "-K", cfg_path,
                "-w", "\n__NYA_HTTP_CODE__:%{http_code}\n", NULL
            };
            execvp("curl", argv);
        }
        _exit(127);
    }

    if (req_body) close(in_pipe[0]);
    close(out_pipe[1]);
    close(err_pipe[1]);

    if (req_body) set_nonblock(in_pipe[1]);
    set_nonblock(out_pipe[0]);
    set_nonblock(err_pipe[0]);

    size_t sent = 0;
    int in_open = (req_body != NULL);
    if (in_open && req_len == 0) {
        close(in_pipe[1]);
        in_open = 0;
    }
    int out_open = 1;
    int err_open = 1;
    nya_buf linebuf, errbuf;
    nya_buf_init(&linebuf);
    nya_buf_init(&errbuf);

    /* Ignore SIGPIPE locally during pipe write */
    void (*old_sigpipe)(int) = signal(SIGPIPE, SIG_IGN);

    while (out_open || err_open || in_open) {
        if (on_cancel && on_cancel(cancel_userdata)) {
            res->cancelled = 1;
            kill(pid, SIGTERM);
            break;
        }
        struct pollfd pfds[3];
        int nfds = 0;
        int idx_in = -1, idx_out = -1, idx_err = -1;
        if (in_open) {
            idx_in = nfds;
            pfds[nfds].fd = in_pipe[1];
            pfds[nfds].events = POLLOUT;
            pfds[nfds].revents = 0;
            nfds++;
        }
        if (out_open) {
            idx_out = nfds;
            pfds[nfds].fd = out_pipe[0];
            pfds[nfds].events = POLLIN;
            pfds[nfds].revents = 0;
            nfds++;
        }
        if (err_open) {
            idx_err = nfds;
            pfds[nfds].fd = err_pipe[0];
            pfds[nfds].events = POLLIN;
            pfds[nfds].revents = 0;
            nfds++;
        }
        int pr = poll(pfds, (nfds_t)nfds, 40);
        if (pr < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (idx_in >= 0 && (pfds[idx_in].revents & (POLLOUT | POLLERR | POLLHUP))) {
            if (pfds[idx_in].revents & POLLERR) {
                close(in_pipe[1]);
                in_open = 0;
            } else {
                ssize_t w = write(in_pipe[1], req_body + sent, req_len - sent);
                if (w > 0) {
                    sent += (size_t)w;
                    if (sent >= req_len) {
                        close(in_pipe[1]);
                        in_open = 0;
                    }
                } else if (w < 0 && errno != EAGAIN && errno != EWOULDBLOCK) {
                    close(in_pipe[1]);
                    in_open = 0;
                }
            }
        }
        if (idx_out >= 0 && (pfds[idx_out].revents & (POLLIN | POLLHUP | POLLERR))) {
            char tmp[4096];
            for (;;) {
                ssize_t r = read(out_pipe[0], tmp, sizeof(tmp));
                if (r > 0) {
                    nya_buf_append(&res->body, tmp, (size_t)r);
                    if (on_line) {
                        nya_buf_append(&linebuf, tmp, (size_t)r);
                        emit_complete_lines(&linebuf, on_line, line_userdata, &res->http_status);
                    }
                } else if (r == 0) {
                    close(out_pipe[0]);
                    out_open = 0;
                    break;
                } else {
                    if (errno == EAGAIN || errno == EWOULDBLOCK) break;
                    close(out_pipe[0]);
                    out_open = 0;
                    break;
                }
            }
        }
        if (idx_err >= 0 && (pfds[idx_err].revents & (POLLIN | POLLHUP | POLLERR))) {
            char tmp[1024];
            for (;;) {
                ssize_t r = read(err_pipe[0], tmp, sizeof(tmp));
                if (r > 0) {
                    nya_buf_append(&errbuf, tmp, (size_t)r);
                } else if (r == 0) {
                    close(err_pipe[0]);
                    err_open = 0;
                    break;
                } else {
                    if (errno == EAGAIN || errno == EWOULDBLOCK) break;
                    close(err_pipe[0]);
                    err_open = 0;
                    break;
                }
            }
        }
    }

    if (in_open) close(in_pipe[1]);
    if (out_open) close(out_pipe[0]);
    if (err_open) close(err_pipe[0]);
    signal(SIGPIPE, old_sigpipe);

    int status = 0;
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
    unlink(cfg_path);

    if (on_line && linebuf.len > 0) {
        nya_buf_append_char(&linebuf, '\n');
        emit_complete_lines(&linebuf, on_line, line_userdata, &res->http_status);
    }

    /* Strip __NYA_HTTP_CODE__:NNN marker from res->body if present */
    if (res->body.data && res->body.len > 0) {
        char *marker = strstr(res->body.data, "__NYA_HTTP_CODE__:");
        if (marker) {
            if (res->http_status == 0) res->http_status = atoi(marker + 18);
            size_t cut = (size_t)(marker - res->body.data);
            while (cut > 0 && (res->body.data[cut - 1] == '\n' || res->body.data[cut - 1] == '\r')) {
                cut--;
            }
            res->body.len = cut;
            res->body.data[cut] = '\0';
        }
    }

    if (!res->cancelled && WIFEXITED(status) && WEXITSTATUS(status) != 0 && res->http_status == 0) {
        int code = WEXITSTATUS(status);
        if (code == 127) {
            snprintf(res->error, sizeof(res->error), "curl binary not found in PATH");
        } else if (errbuf.data && errbuf.len > 0) {
            snprintf(res->error, sizeof(res->error), "curl error (%d): %s", code, errbuf.data);
        } else {
            snprintf(res->error, sizeof(res->error), "curl exited with status %d", code);
        }
    } else if (!res->cancelled && errbuf.data && errbuf.len > 0 && res->http_status == 0) {
        snprintf(res->error, sizeof(res->error), "%s", errbuf.data);
    }

    nya_buf_free(&linebuf);
    nya_buf_free(&errbuf);
    return (res->error[0] == '\0' && !res->cancelled) ? 0 : -1;
}
