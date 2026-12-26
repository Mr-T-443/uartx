#ifndef UARTX_IPC_H
#define UARTX_IPC_H

#include "uartx/codec.h"
#include "uartx/session.h"
#include "uartx/types.h"

/* Run the persistent background session daemon until shutdown or signal */
uartx_err_t uartx_daemon_run(const char *ipc_path);

/* Send a single JSON request to the daemon (auto-spawning it if needed) and receive JSON response */
uartx_err_t uartx_ipc_call(const char *ipc_path,
                           const char *req_json,
                           size_t req_len,
                           uartx_strbuf_t *resp_out,
                           bool auto_spawn);

/* Stop a running daemon cleanly */
uartx_err_t uartx_ipc_stop(const char *ipc_path);

#endif /* UARTX_IPC_H */
