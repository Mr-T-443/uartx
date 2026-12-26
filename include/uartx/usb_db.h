#ifndef UARTX_USB_DB_H
#define UARTX_USB_DB_H

#include "uartx/types.h"

typedef struct {
    uint16_t vid;
    uint16_t pid;
    const char *vendor_name;
    const char *chip_name;
    uint32_t max_baud;
    uint8_t  reset_profile; /* uartx_reset_profile_t */
    bool     supports_custom_baud;
    bool     supports_hw_flow;
    bool     supports_dtr_rts;
} uartx_usb_entry_t;

/* Lookup USB-to-UART chip/board capabilities by VID and PID (returns NULL if unknown) */
const uartx_usb_entry_t *uartx_usb_lookup(uint16_t vid, uint16_t pid);

/* Enrich a discovered uartx_port_info_t using VID/PID and driver hints */
void uartx_usb_enrich_port(uartx_port_info_t *info);

#endif /* UARTX_USB_DB_H */
