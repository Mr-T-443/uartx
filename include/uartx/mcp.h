#ifndef UARTX_MCP_H
#define UARTX_MCP_H

#include "uartx/types.h"

/*
 * Run the native Model Context Protocol (MCP) JSON-RPC 2.0 server over stdio.
 * Supports MCP 2026-07-28 (stateless server/discover + resultType + explicit session handles)
 * and backward-compatible 2025-11-25 / 2025-03-26 / 2024-11-05 (initialize/ping).
 * If ipc_path is non-NULL, proxies session ops through the shared daemon when active,
 * or manages sessions in-process directly for sub-millisecond latency.
 */
uartx_err_t uartx_mcp_serve(const char *ipc_path, bool use_daemon);

/* CLI entry point */
int uartx_cli_main(int argc, char **argv);

#endif /* UARTX_MCP_H */
