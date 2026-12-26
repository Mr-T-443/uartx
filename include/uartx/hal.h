#ifndef UARTX_HAL_H
#define UARTX_HAL_H

#include "uartx/types.h"

typedef struct uartx_port uartx_port_t;

/* Discover all available serial ports & USB-to-UART adapters */
uartx_err_t uartx_hal_discover(uartx_port_info_t *out_ports,
                               size_t max_ports,
                               size_t *out_count);

/* Open and configure a serial port in non-blocking raw mode */
uartx_err_t uartx_hal_open(const char *path,
                           const uartx_port_cfg_t *cfg,
                           uartx_port_t **out_port);

/* Reconfigure an already-open serial port */
uartx_err_t uartx_hal_configure(uartx_port_t *port, const uartx_port_cfg_t *cfg);

/* Close and free port handle */
void uartx_hal_close(uartx_port_t *port);

/* Non-blocking read (returns UARTX_OK with *out_read=0 if EAGAIN, UARTX_ERR_DISCONNECTED on HUP/EIO) */
uartx_err_t uartx_hal_read(uartx_port_t *port, uint8_t *buf, size_t cap, size_t *out_read);

/* Write bytes with timeout (ms); writes all bytes or returns partial count + error */
uartx_err_t uartx_hal_write(uartx_port_t *port,
                            const uint8_t *buf,
                            size_t len,
                            uint32_t timeout_ms,
                            size_t *out_written);

/* Wait for readable data up to timeout_ms; returns true if readable, false on timeout */
uartx_err_t uartx_hal_wait_rx(uartx_port_t *port, uint32_t timeout_ms, bool *ready_out);

/* Flush kernel RX/TX buffers */
uartx_err_t uartx_hal_flush(uartx_port_t *port, bool flush_rx, bool flush_tx);

/* Modem control/status lines (bitmask of UARTX_SIG_*) */
uartx_err_t uartx_hal_get_signals(uartx_port_t *port, uint32_t *sig_mask_out);
uartx_err_t uartx_hal_set_signals(uartx_port_t *port, uint32_t set_mask, uint32_t clear_mask);

/* Send UART BREAK signal for duration_ms (0 = default ~250ms) */
uartx_err_t uartx_hal_send_break(uartx_port_t *port, uint32_t duration_ms);

/* Execute hardware reset/bootloader sequence (ESP32, Arduino, RP2040, STM32, etc.) */
uartx_err_t uartx_hal_reset(uartx_port_t *port,
                            const char *port_path,
                            const uartx_port_cfg_t *cfg,
                            uartx_reset_profile_t profile);

/* Return native OS file descriptor for poll()/epoll() multiplexing (-1 on Win32) */
int uartx_hal_native_fd(const uartx_port_t *port);

/* Return default IPC socket/pipe path for the persistent session daemon */
uartx_err_t uartx_hal_default_ipc_path(char *out, size_t cap);

#endif /* UARTX_HAL_H */
