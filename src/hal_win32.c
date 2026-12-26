#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include "uartx/hal.h"
#include "uartx/time_util.h"
#include "uartx/usb_db.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>

struct uartx_port {
    HANDLE handle;
};

uartx_err_t uartx_hal_discover(uartx_port_info_t *out_ports, size_t max_ports, size_t *out_count) {
    if (out_ports == NULL || out_count == NULL) {
        return UARTX_ERR_INVALID_ARG;
    }
    *out_count = 0u;
    HKEY key = NULL;
    if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, "HARDWARE\\DEVICEMAP\\SERIALCOMM", 0, KEY_READ, &key) != ERROR_SUCCESS) {
        return UARTX_OK;
    }
    for (DWORD idx = 0; *out_count < max_ports; idx++) {
        char val_name[256];
        char data[256];
        DWORD vn_len = sizeof(val_name);
        DWORD d_len = sizeof(data);
        DWORD type = 0;
        LONG rc = RegEnumValueA(key, idx, val_name, &vn_len, NULL, &type, (LPBYTE)data, &d_len);
        if (rc == ERROR_NO_MORE_ITEMS) {
            break;
        }
        if (rc != ERROR_SUCCESS || type != REG_SZ) {
            continue;
        }
        uartx_port_info_t *info = &out_ports[*out_count];
        memset(info, 0, sizeof(*info));
        snprintf(info->path, sizeof(info->path), "%s", data);
        snprintf(info->driver, sizeof(info->driver), "%s", val_name);
        info->is_usb = (strstr(val_name, "USB") != NULL || strstr(val_name, "VCP") != NULL);
        uartx_usb_enrich_port(info);
        (*out_count)++;
    }
    RegCloseKey(key);
    return UARTX_OK;
}

uartx_err_t uartx_hal_configure(uartx_port_t *port, const uartx_port_cfg_t *cfg) {
    if (port == NULL || cfg == NULL || cfg->baud == 0u) {
        return UARTX_ERR_INVALID_ARG;
    }
    DCB dcb;
    memset(&dcb, 0, sizeof(dcb));
    dcb.DCBlength = sizeof(dcb);
    if (!GetCommState(port->handle, &dcb)) {
        return UARTX_ERR_IO;
    }
    dcb.BaudRate = cfg->baud;
    dcb.ByteSize = cfg->data_bits;
    dcb.StopBits = (cfg->stop_bits == 2u) ? TWOSTOPBITS : ONESTOPBIT;
    dcb.Parity = (cfg->parity == UARTX_PARITY_EVEN) ? EVENPARITY :
                 (cfg->parity == UARTX_PARITY_ODD)  ? ODDPARITY : NOPARITY;
    dcb.fBinary = TRUE;
    dcb.fOutxCtsFlow = (cfg->flow_control == UARTX_FLOW_HARDWARE) ? TRUE : FALSE;
    dcb.fRtsControl = (cfg->flow_control == UARTX_FLOW_HARDWARE) ? RTS_CONTROL_HANDSHAKE :
                      (cfg->rts_on_open ? RTS_CONTROL_ENABLE : RTS_CONTROL_DISABLE);
    dcb.fDtrControl = cfg->dtr_on_open ? DTR_CONTROL_ENABLE : DTR_CONTROL_DISABLE;
    dcb.fOutX = (cfg->flow_control == UARTX_FLOW_SOFTWARE) ? TRUE : FALSE;
    dcb.fInX = (cfg->flow_control == UARTX_FLOW_SOFTWARE) ? TRUE : FALSE;
    if (!SetCommState(port->handle, &dcb)) {
        return UARTX_ERR_IO;
    }
    COMMTIMEOUTS to;
    memset(&to, 0, sizeof(to));
    to.ReadIntervalTimeout = MAXDWORD;
    to.ReadTotalTimeoutMultiplier = 0;
    to.ReadTotalTimeoutConstant = 0;
    to.WriteTotalTimeoutMultiplier = 0;
    to.WriteTotalTimeoutConstant = 1000;
    return SetCommTimeouts(port->handle, &to) ? UARTX_OK : UARTX_ERR_IO;
}

uartx_err_t uartx_hal_open(const char *path, const uartx_port_cfg_t *cfg, uartx_port_t **out_port) {
    if (path == NULL || cfg == NULL || out_port == NULL) {
        return UARTX_ERR_INVALID_ARG;
    }
    char full_path[300];
    if (strncmp(path, "\\\\.\\", 4) == 0) {
        snprintf(full_path, sizeof(full_path), "%s", path);
    } else {
        snprintf(full_path, sizeof(full_path), "\\\\.\\%s", path);
    }
    HANDLE h = CreateFileA(full_path, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        DWORD e = GetLastError();
        if (e == ERROR_FILE_NOT_FOUND) return UARTX_ERR_NOT_FOUND;
        if (e == ERROR_ACCESS_DENIED) return UARTX_ERR_PERMISSION;
        return UARTX_ERR_IO;
    }
    uartx_port_t *p = (uartx_port_t *)calloc(1u, sizeof(*p));
    if (p == NULL) {
        CloseHandle(h);
        return UARTX_ERR_NOMEM;
    }
    p->handle = h;
    uartx_err_t err = uartx_hal_configure(p, cfg);
    if (err != UARTX_OK) {
        CloseHandle(h);
        free(p);
        return err;
    }
    *out_port = p;
    return UARTX_OK;
}

void uartx_hal_close(uartx_port_t *port) {
    if (port == NULL) return;
    if (port->handle != INVALID_HANDLE_VALUE) {
        CloseHandle(port->handle);
    }
    free(port);
}

uartx_err_t uartx_hal_read(uartx_port_t *port, uint8_t *buf, size_t cap, size_t *out_read) {
    if (port == NULL || buf == NULL || out_read == NULL) return UARTX_ERR_INVALID_ARG;
    DWORD got = 0;
    if (!ReadFile(port->handle, buf, (DWORD)cap, &got, NULL)) {
        return UARTX_ERR_DISCONNECTED;
    }
    *out_read = (size_t)got;
    return UARTX_OK;
}

uartx_err_t uartx_hal_write(uartx_port_t *port, const uint8_t *buf, size_t len,
                            uint32_t timeout_ms, size_t *out_written) {
    (void)timeout_ms;
    if (port == NULL || out_written == NULL) return UARTX_ERR_INVALID_ARG;
    DWORD sent = 0;
    if (!WriteFile(port->handle, buf, (DWORD)len, &sent, NULL)) {
        return UARTX_ERR_DISCONNECTED;
    }
    *out_written = (size_t)sent;
    return UARTX_OK;
}

uartx_err_t uartx_hal_wait_rx(uartx_port_t *port, uint32_t timeout_ms, bool *ready_out) {
    if (port == NULL || ready_out == NULL) return UARTX_ERR_INVALID_ARG;
    uint64_t start = uartx_now_ms();
    *ready_out = false;
    for (;;) {
        COMSTAT st;
        DWORD errs = 0;
        if (!ClearCommError(port->handle, &errs, &st)) return UARTX_ERR_DISCONNECTED;
        if (st.cbInQue > 0) {
            *ready_out = true;
            return UARTX_OK;
        }
        if (uartx_timed_out_ms(uartx_now_ms(), start, timeout_ms)) return UARTX_OK;
        Sleep(1);
    }
}

uartx_err_t uartx_hal_flush(uartx_port_t *port, bool flush_rx, bool flush_tx) {
    if (port == NULL) return UARTX_ERR_INVALID_ARG;
    DWORD flags = (flush_rx ? PURGE_RXCLEAR : 0u) | (flush_tx ? PURGE_TXCLEAR : 0u);
    return (flags == 0u || PurgeComm(port->handle, flags)) ? UARTX_OK : UARTX_ERR_IO;
}

uartx_err_t uartx_hal_get_signals(uartx_port_t *port, uint32_t *sig_mask_out) {
    if (port == NULL || sig_mask_out == NULL) return UARTX_ERR_INVALID_ARG;
    DWORD st = 0;
    if (!GetCommModemStatus(port->handle, &st)) return UARTX_ERR_IO;
    *sig_mask_out = 0u;
    if (st & MS_CTS_ON)  *sig_mask_out |= UARTX_SIG_CTS;
    if (st & MS_DSR_ON)  *sig_mask_out |= UARTX_SIG_DSR;
    if (st & MS_RLSD_ON) *sig_mask_out |= UARTX_SIG_DCD;
    if (st & MS_RING_ON) *sig_mask_out |= UARTX_SIG_RI;
    return UARTX_OK;
}

uartx_err_t uartx_hal_set_signals(uartx_port_t *port, uint32_t set_mask, uint32_t clear_mask) {
    if (port == NULL) return UARTX_ERR_INVALID_ARG;
    if (set_mask & UARTX_SIG_DTR)   EscapeCommFunction(port->handle, SETDTR);
    if (clear_mask & UARTX_SIG_DTR) EscapeCommFunction(port->handle, CLRDTR);
    if (set_mask & UARTX_SIG_RTS)   EscapeCommFunction(port->handle, SETRTS);
    if (clear_mask & UARTX_SIG_RTS) EscapeCommFunction(port->handle, CLRRTS);
    return UARTX_OK;
}

uartx_err_t uartx_hal_send_break(uartx_port_t *port, uint32_t duration_ms) {
    if (port == NULL) return UARTX_ERR_INVALID_ARG;
    SetCommBreak(port->handle);
    Sleep(duration_ms == 0u ? 250u : duration_ms);
    ClearCommBreak(port->handle);
    return UARTX_OK;
}

uartx_err_t uartx_hal_reset(uartx_port_t *port, const char *port_path,
                            const uartx_port_cfg_t *cfg, uartx_reset_profile_t profile) {
    (void)port_path;
    if (port == NULL) return UARTX_ERR_INVALID_ARG;
    if (profile == UARTX_RESET_BREAK) return uartx_hal_send_break(port, 250u);
    if (profile == UARTX_RESET_DTR_PULSE || profile == UARTX_RESET_ARDUINO) {
        (void)uartx_hal_set_signals(port, UARTX_SIG_DTR, 0u);
        Sleep(100);
        return uartx_hal_set_signals(port, 0u, UARTX_SIG_DTR);
    }
    if (profile == UARTX_RESET_ESP32 || profile == UARTX_RESET_RTS_PULSE) {
        (void)uartx_hal_set_signals(port, UARTX_SIG_RTS, UARTX_SIG_DTR);
        Sleep(100);
        return uartx_hal_set_signals(port, 0u, UARTX_SIG_RTS | UARTX_SIG_DTR);
    }
    if (profile == UARTX_RESET_ESP32_BOOT) {
        (void)uartx_hal_set_signals(port, UARTX_SIG_RTS, UARTX_SIG_DTR);
        Sleep(100);
        (void)uartx_hal_set_signals(port, UARTX_SIG_DTR, UARTX_SIG_RTS);
        Sleep(50);
        return uartx_hal_set_signals(port, 0u, UARTX_SIG_DTR | UARTX_SIG_RTS);
    }
    if (profile == UARTX_RESET_RP2040_BOOT && cfg != NULL) {
        uartx_port_cfg_t touch = *cfg;
        touch.baud = 1200u;
        (void)uartx_hal_configure(port, &touch);
        Sleep(100);
        return uartx_hal_configure(port, cfg);
    }
    return UARTX_OK;
}

int uartx_hal_native_fd(const uartx_port_t *port) {
    (void)port;
    return -1;
}

uartx_err_t uartx_hal_default_ipc_path(char *out, size_t cap) {
    if (out == NULL || cap < 32u) return UARTX_ERR_INVALID_ARG;
    snprintf(out, cap, "\\\\.\\pipe\\uartx_daemon");
    return UARTX_OK;
}
#else
typedef int uartx_hal_win32_tu_t;
#endif /* _WIN32 */
