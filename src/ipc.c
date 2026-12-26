#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#endif

#include "uartx/ipc.h"
#include "uartx/time_util.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if !defined(_WIN32)
static volatile sig_atomic_t g_daemon_stop = 0;

static void on_stop_signal(int sig) {
    (void)sig;
    g_daemon_stop = 1;
}

static uartx_err_t write_all_fd(int fd, const char *buf, size_t len) {
    size_t sent = 0u;
    while (sent < len) {
        ssize_t n = write(fd, buf + sent, len - sent);
        if (n > 0) sent += (size_t)n;
        else if (n < 0 && errno == EINTR) continue;
        else return UARTX_ERR_IO;
    }
    return UARTX_OK;
}

static uartx_err_t read_line_fd(int fd, uartx_strbuf_t *out, uint32_t timeout_ms) {
    uint64_t start = uartx_now_ms();
    char tmp[4096];
    for (;;) {
        uint32_t rem = uartx_remaining_ms(uartx_now_ms(), start, timeout_ms);
        struct pollfd pfd = {fd, POLLIN, 0};
        int r = poll(&pfd, 1, (int)rem);
        if (r < 0) {
            if (errno == EINTR) continue;
            return UARTX_ERR_IO;
        }
        if (r == 0) return UARTX_ERR_TIMEOUT;
        ssize_t n = read(fd, tmp, sizeof(tmp));
        if (n <= 0) return (out->len > 0u) ? UARTX_OK : UARTX_ERR_DISCONNECTED;
        for (ssize_t i = 0; i < n; i++) {
            if (tmp[i] == '\n') {
                uartx_sb_append_mem(out, tmp, (size_t)i);
                return out->oom ? UARTX_ERR_NOMEM : UARTX_OK;
            }
        }
        if (out->len + (size_t)n > UARTX_MAX_IPC_FRAME_BYTES) return UARTX_ERR_OVERFLOW;
        uartx_sb_append_mem(out, tmp, (size_t)n);
    }
}

static void append_parse_err(uartx_strbuf_t *resp, const uartx_json_err_t *jerr) {
    uartx_sb_append_str(resp, "{\"ok\":false,\"error\":\"parse_error\",\"reason\":");
    uartx_sb_append_json_cstr(resp, jerr->reason != NULL ? jerr->reason : "invalid_json");
    uartx_sb_append_str(resp, ",\"expected\":");
    uartx_sb_append_json_cstr(resp, jerr->expected != NULL ? jerr->expected : "valid JSON");
    uartx_sb_append_str(resp, ",\"line\":");
    uartx_sb_append_u64(resp, (uint64_t)jerr->line);
    uartx_sb_append_str(resp, ",\"col\":");
    uartx_sb_append_u64(resp, (uint64_t)jerr->col);
    uartx_sb_append_str(resp, ",\"offset\":");
    uartx_sb_append_u64(resp, (uint64_t)jerr->offset);
    uartx_sb_append_char(resp, '}');
}

static void handle_client_fd(uartx_mgr_t *mgr, int cfd, bool *shutdown_req) {
    uartx_strbuf_t req;
    uartx_strbuf_t resp;
    uartx_sb_init(&req);
    uartx_sb_init(&resp);
    if (read_line_fd(cfd, &req, 5000u) == UARTX_OK && req.len > 0u) {
        uartx_json_val_t *doc = NULL;
        uartx_json_err_t jerr;
        if (uartx_json_parse_ex(req.data, req.len, &doc, &jerr) == UARTX_OK) {
            const char *op = uartx_json_get_str(doc, "op", "");
            const uartx_json_val_t *args = uartx_json_obj_get(doc, "args");
            if (strcmp(op, "shutdown") == 0) {
                uartx_sb_append_str(&resp, "{\"ok\":true,\"shutdown\":true}");
                *shutdown_req = true;
            } else if (strcmp(op, "ping") == 0) {
                uartx_sb_append_str(&resp, "{\"ok\":true,\"pong\":true,\"version\":\"" UARTX_VERSION "\",\"pid\":");
                uartx_sb_append_u64(&resp, (uint64_t)getpid());
                uartx_sb_append_str(&resp, ",\"active_sessions\":");
                uartx_sb_append_u64(&resp, (uint64_t)mgr->count);
                uartx_sb_append_char(&resp, '}');
            } else {
                (void)uartx_dispatch_op(mgr, op, args != NULL ? args : doc, &resp);
            }
            uartx_json_free(doc);
        } else {
            append_parse_err(&resp, &jerr);
        }
        uartx_sb_append_char(&resp, '\n');
        (void)write_all_fd(cfd, resp.data, resp.len);
    }
    uartx_sb_free(&req);
    uartx_sb_free(&resp);
    close(cfd);
}

static int bind_unix_socket(const char *path) {
    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) return -1;
    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    if (strlen(path) >= sizeof(addr.sun_path)) { close(fd); return -1; }
    snprintf(addr.sun_path, sizeof(addr.sun_path), "%s", path);
    unlink(path);
    if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0 || listen(fd, 16) != 0) {
        close(fd);
        return -1;
    }
    return fd;
}

uartx_err_t uartx_daemon_run(const char *ipc_path) {
    char default_path[UARTX_MAX_PATH_LEN];
    const char *path = ipc_path;
    if (path == NULL || path[0] == '\0') {
        uartx_hal_default_ipc_path(default_path, sizeof(default_path));
        path = default_path;
    }
    int lfd = bind_unix_socket(path);
    if (lfd < 0) return UARTX_ERR_IO;
    g_daemon_stop = 0;
    signal(SIGTERM, on_stop_signal);
    signal(SIGINT, on_stop_signal);
    signal(SIGPIPE, SIG_IGN);

    uartx_mgr_t mgr;
    uartx_mgr_init(&mgr);
    bool shutdown_req = false;

    while (!g_daemon_stop && !shutdown_req) {
        struct pollfd pfds[UARTX_MAX_SESSIONS + 1u];
        pfds[0].fd = lfd;
        pfds[0].events = POLLIN;
        pfds[0].revents = 0;
        nfds_t nfds = 1;
        for (size_t i = 0u; i < mgr.count; i++) {
            int sfd = uartx_hal_native_fd(mgr.sessions[i]->port);
            if (mgr.sessions[i]->state == UARTX_STATE_CONNECTED && sfd >= 0) {
                pfds[nfds].fd = sfd;
                pfds[nfds].events = POLLIN;
                pfds[nfds].revents = 0;
                nfds++;
            }
        }
        int r = poll(pfds, nfds, 50);
        if (r > 0 && (pfds[0].revents & POLLIN)) {
            int cfd = accept(lfd, NULL, NULL);
            if (cfd >= 0) handle_client_fd(&mgr, cfd, &shutdown_req);
        }
        uartx_mgr_poll_once(&mgr, 0u);
    }

    uartx_mgr_destroy(&mgr);
    close(lfd);
    unlink(path);
    return UARTX_OK;
}

static int connect_unix_socket(const char *path) {
    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) return -1;
    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    if (strlen(path) >= sizeof(addr.sun_path)) { close(fd); return -1; }
    snprintf(addr.sun_path, sizeof(addr.sun_path), "%s", path);
    if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) { close(fd); return -1; }
    return fd;
}

static void spawn_daemon_bg(const char *path) {
    pid_t pid = fork();
    if (pid == 0) {
        (void)setsid();
        int nullfd = open("/dev/null", O_RDWR);
        if (nullfd >= 0) {
            dup2(nullfd, STDIN_FILENO);
            dup2(nullfd, STDOUT_FILENO);
            dup2(nullfd, STDERR_FILENO);
            if (nullfd > 2) close(nullfd);
        }
        (void)uartx_daemon_run(path);
        _exit(0);
    }
}

uartx_err_t uartx_ipc_call(const char *ipc_path, const char *req_json, size_t req_len,
                           uartx_strbuf_t *resp_out, bool auto_spawn) {
    char default_path[UARTX_MAX_PATH_LEN];
    const char *path = ipc_path;
    if (path == NULL || path[0] == '\0') {
        uartx_hal_default_ipc_path(default_path, sizeof(default_path));
        path = default_path;
    }
    int fd = connect_unix_socket(path);
    if (fd < 0 && auto_spawn) {
        spawn_daemon_bg(path);
        for (int tries = 0; tries < 40 && fd < 0; tries++) {
            uartx_sleep_ms(10u);
            fd = connect_unix_socket(path);
        }
    }
    if (fd < 0) return UARTX_ERR_DISCONNECTED;
    uartx_err_t err = write_all_fd(fd, req_json, req_len);
    if (err == UARTX_OK) err = write_all_fd(fd, "\n", 1u);
    if (err == UARTX_OK) err = read_line_fd(fd, resp_out, 30000u);
    close(fd);
    return err;
}

uartx_err_t uartx_ipc_stop(const char *ipc_path) {
    uartx_strbuf_t resp;
    uartx_sb_init(&resp);
    const char *msg = "{\"op\":\"shutdown\"}";
    uartx_err_t err = uartx_ipc_call(ipc_path, msg, strlen(msg), &resp, false);
    uartx_sb_free(&resp);
    return err;
}
#else
uartx_err_t uartx_daemon_run(const char *ipc_path) { (void)ipc_path; return UARTX_ERR_UNSUPPORTED; }
uartx_err_t uartx_ipc_call(const char *ipc_path, const char *req_json, size_t req_len,
                           uartx_strbuf_t *resp_out, bool auto_spawn) {
    (void)ipc_path; (void)req_json; (void)req_len; (void)resp_out; (void)auto_spawn;
    return UARTX_ERR_UNSUPPORTED;
}
uartx_err_t uartx_ipc_stop(const char *ipc_path) { (void)ipc_path; return UARTX_ERR_UNSUPPORTED; }
#endif
