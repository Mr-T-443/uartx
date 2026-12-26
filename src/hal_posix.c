#if !defined(_WIN32)
#define _DEFAULT_SOURCE
#define _DARWIN_C_SOURCE
#define _POSIX_C_SOURCE 200809L

#include "uartx/hal.h"
#include "uartx/time_util.h"
#include "uartx/usb_db.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <termios.h>
#include <unistd.h>

#if defined(__linux__)
#include <linux/serial.h>
#elif defined(__APPLE__)
#include <IOKit/serial/ioss.h>
#endif

struct uartx_port {
    int fd;
    bool is_pty;
};

static bool read_sysfs_line(const char *path, char *out, size_t cap) {
    FILE *fp = fopen(path, "r");
    if (fp == NULL) {
        return false;
    }
    bool ok = (fgets(out, (int)cap, fp) != NULL);
    fclose(fp);
    if (!ok) {
        out[0] = '\0';
        return false;
    }
    size_t n = strlen(out);
    while (n > 0u && (out[n - 1u] == '\n' || out[n - 1u] == '\r' || out[n - 1u] == ' ')) {
        out[--n] = '\0';
    }
    return n > 0u;
}

static bool parse_hex_u16(const char *s, uint16_t *out) {
    char *end = NULL;
    unsigned long v = strtoul(s, &end, 16);
    if (end == s || v > 0xFFFFul) {
        return false;
    }
    *out = (uint16_t)v;
    return true;
}

#if defined(__linux__)
static void populate_linux_sysfs(const char *name, uartx_port_info_t *info) {
    char sys_dev[512];
    char real_dev[PATH_MAX];
    snprintf(sys_dev, sizeof(sys_dev), "/sys/class/tty/%s/device", name);
    if (realpath(sys_dev, real_dev) == NULL) {
        return;
    }
    char drv_link[PATH_MAX + 16];
    char drv_real[PATH_MAX];
    snprintf(drv_link, sizeof(drv_link), "%s/driver", real_dev);
    if (realpath(drv_link, drv_real) != NULL) {
        const char *slash = strrchr(drv_real, '/');
        snprintf(info->driver, sizeof(info->driver), "%.*s", (int)(sizeof(info->driver) - 1u), slash != NULL ? slash + 1 : drv_real);
    }
    /* Walk up parent directories to find USB idVendor/idProduct */
    char cur[PATH_MAX];
    snprintf(cur, sizeof(cur), "%s", real_dev);
    for (int depth = 0; depth < 6; depth++) {
        char vid_path[PATH_MAX + 32];
        char pid_path[PATH_MAX + 32];
        char buf[64];
        snprintf(vid_path, sizeof(vid_path), "%s/idVendor", cur);
        snprintf(pid_path, sizeof(pid_path), "%s/idProduct", cur);
        if (read_sysfs_line(vid_path, buf, sizeof(buf)) && parse_hex_u16(buf, &info->vid)) {
            if (read_sysfs_line(pid_path, buf, sizeof(buf))) {
                (void)parse_hex_u16(buf, &info->pid);
            }
            info->is_usb = true;
            char fpath[PATH_MAX + 32];
            snprintf(fpath, sizeof(fpath), "%s/manufacturer", cur);
            (void)read_sysfs_line(fpath, info->manufacturer, sizeof(info->manufacturer));
            snprintf(fpath, sizeof(fpath), "%s/product", cur);
            (void)read_sysfs_line(fpath, info->product, sizeof(info->product));
            snprintf(fpath, sizeof(fpath), "%s/serial", cur);
            (void)read_sysfs_line(fpath, info->serial, sizeof(info->serial));
            break;
        }
        char *slash = strrchr(cur, '/');
        if (slash == NULL || slash == cur) {
            break;
        }
        *slash = '\0';
    }
}

static bool is_linux_serial_name(const char *name) {
    return strncmp(name, "ttyUSB", 6) == 0 ||
           strncmp(name, "ttyACM", 6) == 0 ||
           strncmp(name, "ttyAMA", 6) == 0 ||
           strncmp(name, "ttyS", 4) == 0 ||
           strncmp(name, "rfcomm", 6) == 0;
}
#endif

uartx_err_t uartx_hal_discover(uartx_port_info_t *out_ports, size_t max_ports, size_t *out_count) {
    if (out_ports == NULL || out_count == NULL) {
        return UARTX_ERR_INVALID_ARG;
    }
    *out_count = 0u;
#if defined(__linux__)
    DIR *dir = opendir("/sys/class/tty");
    if (dir == NULL) {
        return UARTX_ERR_IO;
    }
    struct dirent *de = NULL;
    while ((de = readdir(dir)) != NULL && *out_count < max_ports) {
        if (!is_linux_serial_name(de->d_name)) {
            continue;
        }
        /* Skip unbacked ttyS* ports unless they have a real device symlink */
        if (strncmp(de->d_name, "ttyS", 4) == 0) {
            char probe[300];
            struct stat st;
            snprintf(probe, sizeof(probe), "/sys/class/tty/%s/device", de->d_name);
            if (stat(probe, &st) != 0) {
                continue;
            }
        }
        uartx_port_info_t *info = &out_ports[*out_count];
        memset(info, 0, sizeof(*info));
        snprintf(info->path, sizeof(info->path), "/dev/%.*s", (int)(sizeof(info->path) - 6u), de->d_name);
        populate_linux_sysfs(de->d_name, info);
        uartx_usb_enrich_port(info);
        (*out_count)++;
    }
    closedir(dir);
    return UARTX_OK;
#elif defined(__APPLE__)
    DIR *dir = opendir("/dev");
    if (dir == NULL) {
        return UARTX_ERR_IO;
    }
    struct dirent *de = NULL;
    while ((de = readdir(dir)) != NULL && *out_count < max_ports) {
        if (strncmp(de->d_name, "cu.", 3) != 0) {
            continue;
        }
        uartx_port_info_t *info = &out_ports[*out_count];
        memset(info, 0, sizeof(*info));
        snprintf(info->path, sizeof(info->path), "/dev/%.*s", (int)(sizeof(info->path) - 6u), de->d_name);
        info->is_usb = (strstr(de->d_name, "usb") != NULL || strstr(de->d_name, "USB") != NULL);
        uartx_usb_enrich_port(info);
        (*out_count)++;
    }
    closedir(dir);
    return UARTX_OK;
#else
    (void)max_ports;
    return UARTX_OK;
#endif
}

static speed_t std_baud_code(uint32_t baud) {
    static const struct {
        uint32_t rate;
        speed_t  code;
    } k_bauds[] = {
        {9600u, B9600}, {19200u, B19200}, {38400u, B38400},
        {57600u, B57600}, {115200u, B115200}, {230400u, B230400},
#ifdef B460800
        {460800u, B460800},
#endif
#ifdef B500000
        {500000u, B500000},
#endif
#ifdef B921600
        {921600u, B921600},
#endif
#ifdef B1000000
        {1000000u, B1000000},
#endif
#ifdef B1500000
        {1500000u, B1500000},
#endif
#ifdef B2000000
        {2000000u, B2000000},
#endif
#ifdef B3000000
        {3000000u, B3000000},
#endif
#ifdef B4000000
        {4000000u, B4000000},
#endif
        {1200u, B1200}, {2400u, B2400}, {4800u, B4800}
    };
    for (size_t i = 0u; i < sizeof(k_bauds) / sizeof(k_bauds[0]); i++) {
        if (k_bauds[i].rate == baud) {
            return k_bauds[i].code;
        }
    }
    return B0;
}

static void apply_cflag_settings(struct termios *tio, const uartx_port_cfg_t *cfg) {
    cfmakeraw(tio);
    tio->c_cflag |= (CLOCAL | CREAD);
    tio->c_cflag &= ~(tcflag_t)CSIZE;
    if (cfg->data_bits == 5u)      tio->c_cflag |= CS5;
    else if (cfg->data_bits == 6u) tio->c_cflag |= CS6;
    else if (cfg->data_bits == 7u) tio->c_cflag |= CS7;
    else                           tio->c_cflag |= CS8;

    if (cfg->stop_bits == 2u) tio->c_cflag |= CSTOPB;
    else                      tio->c_cflag &= ~(tcflag_t)CSTOPB;

    tio->c_cflag &= ~(tcflag_t)(PARENB | PARODD);
    if (cfg->parity == UARTX_PARITY_EVEN)      tio->c_cflag |= PARENB;
    else if (cfg->parity == UARTX_PARITY_ODD)  tio->c_cflag |= (PARENB | PARODD);

#ifdef CRTSCTS
    if (cfg->flow_control == UARTX_FLOW_HARDWARE) tio->c_cflag |= CRTSCTS;
    else                                          tio->c_cflag &= ~(tcflag_t)CRTSCTS;
#endif
    if (cfg->flow_control == UARTX_FLOW_SOFTWARE) tio->c_iflag |= (IXON | IXOFF);
    else                                          tio->c_iflag &= ~(tcflag_t)(IXON | IXOFF | IXANY);
    tio->c_cc[VMIN] = 1;
    tio->c_cc[VTIME] = 0;
}

uartx_err_t uartx_hal_configure(uartx_port_t *port, const uartx_port_cfg_t *cfg) {
    if (port == NULL || cfg == NULL || cfg->baud == 0u) {
        return UARTX_ERR_INVALID_ARG;
    }
    struct termios tio;
    if (tcgetattr(port->fd, &tio) != 0) {
        return UARTX_ERR_IO;
    }
    apply_cflag_settings(&tio, cfg);
    speed_t sp = std_baud_code(cfg->baud);
    if (sp != B0) {
        cfsetispeed(&tio, sp);
        cfsetospeed(&tio, sp);
    }
    if (tcsetattr(port->fd, TCSANOW, &tio) != 0) {
        return UARTX_ERR_IO;
    }
#if defined(__APPLE__)
    if (sp == B0) {
        speed_t custom = (speed_t)cfg->baud;
        if (ioctl(port->fd, IOSSIOSPEED, &custom) != 0) {
            return UARTX_ERR_UNSUPPORTED;
        }
    }
#endif
    return UARTX_OK;
}

uartx_err_t uartx_hal_open(const char *path, const uartx_port_cfg_t *cfg, uartx_port_t **out_port) {
    if (path == NULL || cfg == NULL || out_port == NULL) {
        return UARTX_ERR_INVALID_ARG;
    }
    *out_port = NULL;
    int fd = open(path, O_RDWR | O_NOCTTY | O_NONBLOCK);
    if (fd < 0) {
        if (errno == EACCES || errno == EPERM) return UARTX_ERR_PERMISSION;
        if (errno == ENOENT) return UARTX_ERR_NOT_FOUND;
        if (errno == EBUSY) return UARTX_ERR_BUSY;
        return UARTX_ERR_IO;
    }
    bool is_pty = (strstr(path, "/pts/") != NULL || strstr(path, "ptyp") != NULL);
#ifdef TIOCEXCL
    if (cfg->exclusive && !is_pty) {
        (void)ioctl(fd, TIOCEXCL);
    }
#endif
    uartx_port_t *p = (uartx_port_t *)calloc(1u, sizeof(*p));
    if (p == NULL) {
        close(fd);
        return UARTX_ERR_NOMEM;
    }
    p->fd = fd;
    p->is_pty = is_pty;
    uartx_err_t err = uartx_hal_configure(p, cfg);
    if (err != UARTX_OK) {
        close(fd);
        free(p);
        return err;
    }
    if (!is_pty) {
        uint32_t set_m = (cfg->dtr_on_open ? UARTX_SIG_DTR : 0u) |
                         (cfg->rts_on_open ? UARTX_SIG_RTS : 0u);
        uint32_t clr_m = (!cfg->dtr_on_open ? UARTX_SIG_DTR : 0u) |
                         (!cfg->rts_on_open ? UARTX_SIG_RTS : 0u);
        (void)uartx_hal_set_signals(p, set_m, clr_m);
    }
    *out_port = p;
    return UARTX_OK;
}

void uartx_hal_close(uartx_port_t *port) {
    if (port == NULL) return;
    if (port->fd >= 0) {
        close(port->fd);
        port->fd = -1;
    }
    free(port);
}

uartx_err_t uartx_hal_read(uartx_port_t *port, uint8_t *buf, size_t cap, size_t *out_read) {
    if (port == NULL || buf == NULL || out_read == NULL) {
        return UARTX_ERR_INVALID_ARG;
    }
    *out_read = 0u;
    ssize_t n = read(port->fd, buf, cap);
    if (n > 0) {
        *out_read = (size_t)n;
        return UARTX_OK;
    }
    if (n == 0) {
        return UARTX_ERR_DISCONNECTED;
    }
    if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) {
        return UARTX_OK;
    }
    if (errno == EIO || errno == ENXIO || errno == ENODEV || errno == EBADF) {
        return UARTX_ERR_DISCONNECTED;
    }
    return UARTX_ERR_IO;
}

uartx_err_t uartx_hal_write(uartx_port_t *port, const uint8_t *buf, size_t len,
                            uint32_t timeout_ms, size_t *out_written) {
    if (port == NULL || (buf == NULL && len > 0u) || out_written == NULL) {
        return UARTX_ERR_INVALID_ARG;
    }
    *out_written = 0u;
    uint64_t start = uartx_now_ms();
    while (*out_written < len) {
        ssize_t n = write(port->fd, buf + *out_written, len - *out_written);
        if (n > 0) {
            *out_written += (size_t)n;
            continue;
        }
        if (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) {
            return (errno == EIO || errno == EPIPE || errno == ENODEV)
                       ? UARTX_ERR_DISCONNECTED
                       : UARTX_ERR_IO;
        }
        uint32_t rem = uartx_remaining_ms(uartx_now_ms(), start, timeout_ms);
        if (rem == 0u) {
            return UARTX_ERR_TIMEOUT;
        }
        struct pollfd pfd = {port->fd, POLLOUT, 0};
        int r = poll(&pfd, 1, (int)rem);
        if (r < 0 && errno != EINTR) {
            return UARTX_ERR_IO;
        }
        if (r > 0 && (pfd.revents & (POLLERR | POLLHUP | POLLNVAL))) {
            return UARTX_ERR_DISCONNECTED;
        }
    }
    return UARTX_OK;
}

uartx_err_t uartx_hal_wait_rx(uartx_port_t *port, uint32_t timeout_ms, bool *ready_out) {
    if (port == NULL || ready_out == NULL) {
        return UARTX_ERR_INVALID_ARG;
    }
    *ready_out = false;
    struct pollfd pfd = {port->fd, POLLIN, 0};
    int r = poll(&pfd, 1, (int)timeout_ms);
    if (r < 0) {
        return (errno == EINTR) ? UARTX_OK : UARTX_ERR_IO;
    }
    if (r == 0) {
        return UARTX_OK;
    }
    if (pfd.revents & (POLLERR | POLLHUP | POLLNVAL)) {
        return UARTX_ERR_DISCONNECTED;
    }
    *ready_out = (pfd.revents & POLLIN) != 0;
    return UARTX_OK;
}

uartx_err_t uartx_hal_flush(uartx_port_t *port, bool flush_rx, bool flush_tx) {
    if (port == NULL) return UARTX_ERR_INVALID_ARG;
    int q = 0;
    if (flush_rx && flush_tx) q = TCIOFLUSH;
    else if (flush_rx) q = TCIFLUSH;
    else if (flush_tx) q = TCOFLUSH;
    else return UARTX_OK;
    return (tcflush(port->fd, q) == 0) ? UARTX_OK : UARTX_ERR_IO;
}

uartx_err_t uartx_hal_get_signals(uartx_port_t *port, uint32_t *sig_mask_out) {
    if (port == NULL || sig_mask_out == NULL) return UARTX_ERR_INVALID_ARG;
    *sig_mask_out = 0u;
    int status = 0;
    if (ioctl(port->fd, TIOCMGET, &status) != 0) {
        return port->is_pty ? UARTX_OK : UARTX_ERR_UNSUPPORTED;
    }
    if (status & TIOCM_DTR) *sig_mask_out |= UARTX_SIG_DTR;
    if (status & TIOCM_RTS) *sig_mask_out |= UARTX_SIG_RTS;
    if (status & TIOCM_CTS) *sig_mask_out |= UARTX_SIG_CTS;
    if (status & TIOCM_DSR) *sig_mask_out |= UARTX_SIG_DSR;
    if (status & TIOCM_CAR) *sig_mask_out |= UARTX_SIG_DCD;
    if (status & TIOCM_RNG) *sig_mask_out |= UARTX_SIG_RI;
    return UARTX_OK;
}

uartx_err_t uartx_hal_set_signals(uartx_port_t *port, uint32_t set_mask, uint32_t clear_mask) {
    if (port == NULL) return UARTX_ERR_INVALID_ARG;
    int status = 0;
    if (ioctl(port->fd, TIOCMGET, &status) != 0) {
        return port->is_pty ? UARTX_OK : UARTX_ERR_UNSUPPORTED;
    }
    if (set_mask & UARTX_SIG_DTR)   status |= TIOCM_DTR;
    if (set_mask & UARTX_SIG_RTS)   status |= TIOCM_RTS;
    if (clear_mask & UARTX_SIG_DTR) status &= ~TIOCM_DTR;
    if (clear_mask & UARTX_SIG_RTS) status &= ~TIOCM_RTS;
    if (ioctl(port->fd, TIOCMSET, &status) != 0) {
        return UARTX_ERR_IO;
    }
    return UARTX_OK;
}

uartx_err_t uartx_hal_send_break(uartx_port_t *port, uint32_t duration_ms) {
    if (port == NULL) return UARTX_ERR_INVALID_ARG;
    int dur = (duration_ms == 0u) ? 0 : (int)(duration_ms / 250u + 1u);
    return (tcsendbreak(port->fd, dur) == 0) ? UARTX_OK : UARTX_ERR_IO;
}

uartx_err_t uartx_hal_reset(uartx_port_t *port, const char *port_path,
                            const uartx_port_cfg_t *cfg, uartx_reset_profile_t profile) {
    (void)port_path;
    if (port == NULL) return UARTX_ERR_INVALID_ARG;
    if (profile == UARTX_RESET_NONE) return UARTX_OK;
    if (profile == UARTX_RESET_BREAK) return uartx_hal_send_break(port, 250u);
    if (profile == UARTX_RESET_DTR_PULSE || profile == UARTX_RESET_ARDUINO) {
        (void)uartx_hal_set_signals(port, UARTX_SIG_DTR, 0u);
        uartx_sleep_ms(100u);
        return uartx_hal_set_signals(port, 0u, UARTX_SIG_DTR);
    }
    if (profile == UARTX_RESET_RTS_PULSE || profile == UARTX_RESET_ESP32) {
        /* Hold EN low via RTS, keep GPIO0 high via DTR=0, then release EN */
        (void)uartx_hal_set_signals(port, UARTX_SIG_RTS, UARTX_SIG_DTR);
        uartx_sleep_ms(100u);
        return uartx_hal_set_signals(port, 0u, UARTX_SIG_RTS | UARTX_SIG_DTR);
    }
    if (profile == UARTX_RESET_ESP32_BOOT) {
        /* Standard esptool classic reset: EN=0 (RTS=1,DTR=0) -> IO0=0,EN=1 (DTR=1,RTS=0) -> release */
        (void)uartx_hal_set_signals(port, UARTX_SIG_RTS, UARTX_SIG_DTR);
        uartx_sleep_ms(100u);
        (void)uartx_hal_set_signals(port, UARTX_SIG_DTR, UARTX_SIG_RTS);
        uartx_sleep_ms(50u);
        return uartx_hal_set_signals(port, 0u, UARTX_SIG_DTR | UARTX_SIG_RTS);
    }
    if (profile == UARTX_RESET_STM32_BOOT) {
        (void)uartx_hal_set_signals(port, UARTX_SIG_DTR | UARTX_SIG_RTS, 0u);
        uartx_sleep_ms(100u);
        (void)uartx_hal_set_signals(port, UARTX_SIG_DTR, UARTX_SIG_RTS);
        uartx_sleep_ms(100u);
        return uartx_hal_set_signals(port, 0u, UARTX_SIG_DTR | UARTX_SIG_RTS);
    }
    if (profile == UARTX_RESET_RP2040_BOOT && cfg != NULL) {
        uartx_port_cfg_t touch = *cfg;
        touch.baud = 1200u;
        (void)uartx_hal_configure(port, &touch);
        uartx_sleep_ms(100u);
        return uartx_hal_configure(port, cfg);
    }
    return UARTX_ERR_UNSUPPORTED;
}

int uartx_hal_native_fd(const uartx_port_t *port) {
    return (port != NULL) ? port->fd : -1;
}

uartx_err_t uartx_hal_default_ipc_path(char *out, size_t cap) {
    if (out == NULL || cap < 32u) return UARTX_ERR_INVALID_ARG;
    const char *env = getenv("UARTX_SOCKET");
    if (env != NULL && env[0] != '\0') {
        snprintf(out, cap, "%s", env);
        return UARTX_OK;
    }
    const char *xdg = getenv("XDG_RUNTIME_DIR");
    if (xdg != NULL && xdg[0] != '\0') {
        snprintf(out, cap, "%s/uartx.sock", xdg);
    } else {
        snprintf(out, cap, "/tmp/uartx-%lu.sock", (unsigned long)getuid());
    }
    return UARTX_OK;
}
#else
typedef int uartx_hal_posix_tu_t;
#endif /* !_WIN32 */
