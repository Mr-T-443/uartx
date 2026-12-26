#include "uartx/usb_db.h"

#include <stdio.h>
#include <string.h>

/* Sorted by (vid, pid) for O(log N) binary search */
static const uartx_usb_entry_t k_usb_db[] = {
    /* FTDI */
    {0x0403u, 0x6001u, "FTDI", "FT232R USB-UART",        3000000u, UARTX_RESET_DTR_PULSE,  true, true,  true},
    {0x0403u, 0x6010u, "FTDI", "FT2232H Dual USB-UART", 12000000u, UARTX_RESET_ESP32,      true, true,  true},
    {0x0403u, 0x6011u, "FTDI", "FT4232H Quad USB-UART", 12000000u, UARTX_RESET_DTR_PULSE,  true, true,  true},
    {0x0403u, 0x6014u, "FTDI", "FT232H Single HS-UART", 12000000u, UARTX_RESET_DTR_PULSE,  true, true,  true},
    {0x0403u, 0x6015u, "FTDI", "FT230X/FT231X USB-UART", 3000000u, UARTX_RESET_DTR_PULSE,  true, true,  true},
    /* STMicroelectronics */
    {0x0483u, 0x3748u, "STMicroelectronics", "ST-LINK/V2",        2000000u, UARTX_RESET_STM32_BOOT, true, false, true},
    {0x0483u, 0x374Bu, "STMicroelectronics", "ST-LINK/V2-1 VCP",  4500000u, UARTX_RESET_STM32_BOOT, true, false, true},
    {0x0483u, 0x374Eu, "STMicroelectronics", "ST-LINK/V3 VCP",   12000000u, UARTX_RESET_STM32_BOOT, true, true,  true},
    {0x0483u, 0x374Fu, "STMicroelectronics", "ST-LINK/V3 Dual",  12000000u, UARTX_RESET_STM32_BOOT, true, true,  true},
    {0x0483u, 0x5740u, "STMicroelectronics", "STM32 Virtual COM", 4500000u, UARTX_RESET_STM32_BOOT, true, false, true},
    /* Microchip */
    {0x04D8u, 0x000Au, "Microchip", "MCP2200 USB-UART",  921600u, UARTX_RESET_DTR_PULSE, true, true,  true},
    {0x04D8u, 0x00DDu, "Microchip", "MCP2221 USB-UART",  460800u, UARTX_RESET_DTR_PULSE, true, false, true},
    /* Prolific */
    {0x067Bu, 0x2303u, "Prolific", "PL2303 USB-Serial",  1228800u, UARTX_RESET_DTR_PULSE, false, true, true},
    {0x067Bu, 0x23A3u, "Prolific", "PL2303GC/HXN",      12000000u, UARTX_RESET_DTR_PULSE, true,  true, true},
    {0x067Bu, 0x23C3u, "Prolific", "PL2303GT",           6000000u, UARTX_RESET_DTR_PULSE, true,  true, true},
    /* Silicon Labs */
    {0x10C4u, 0xEA60u, "Silicon Labs", "CP2102/CP2104 USB-UART", 2000000u, UARTX_RESET_ESP32, true, true, true},
    {0x10C4u, 0xEA70u, "Silicon Labs", "CP2105 Dual USB-UART",   2000000u, UARTX_RESET_ESP32, true, true, true},
    {0x10C4u, 0xEA71u, "Silicon Labs", "CP2108 Quad USB-UART",   2000000u, UARTX_RESET_ESP32, true, true, true},
    /* SEGGER */
    {0x1366u, 0x0105u, "SEGGER", "J-Link CDC UART",      4000000u, UARTX_RESET_DTR_PULSE, true, true, true},
    {0x1366u, 0x1015u, "SEGGER", "J-Link OB CDC UART",   4000000u, UARTX_RESET_DTR_PULSE, true, true, true},
    {0x1366u, 0x1020u, "SEGGER", "J-Link Pro CDC UART",  4000000u, UARTX_RESET_DTR_PULSE, true, true, true},
    /* Nordic Semiconductor */
    {0x1915u, 0x520Fu, "Nordic", "nRF52 USB CDC",        1000000u, UARTX_RESET_DTR_PULSE, true, true, true},
    /* WCH (QinHeng) */
    {0x1A86u, 0x55D3u, "WCH", "CH343 USB-UART",          6000000u, UARTX_RESET_ESP32, true, true,  true},
    {0x1A86u, 0x55D4u, "WCH", "CH9102 USB-UART",         4000000u, UARTX_RESET_ESP32, true, true,  true},
    {0x1A86u, 0x7522u, "WCH", "CH340K USB-UART",         2000000u, UARTX_RESET_ESP32, true, false, true},
    {0x1A86u, 0x7523u, "WCH", "CH340/CH341 USB-UART",    2000000u, UARTX_RESET_ESP32, true, false, true},
    /* Black Magic Probe */
    {0x1D50u, 0x6018u, "Black Sphere", "Black Magic Probe UART", 2000000u, UARTX_RESET_DTR_PULSE, true, false, true},
    /* Arduino */
    {0x2341u, 0x0042u, "Arduino", "Mega 2560",           1000000u, UARTX_RESET_ARDUINO, true, false, true},
    {0x2341u, 0x0043u, "Arduino", "Uno R3",              1000000u, UARTX_RESET_ARDUINO, true, false, true},
    {0x2341u, 0x0069u, "Arduino", "Uno R4 Minima",       2000000u, UARTX_RESET_ARDUINO, true, false, true},
    {0x2341u, 0x1002u, "Arduino", "Uno R4 WiFi",         2000000u, UARTX_RESET_ARDUINO, true, false, true},
    {0x2341u, 0x8036u, "Arduino", "Leonardo",            1000000u, UARTX_RESET_RP2040_BOOT, true, false, true},
    /* Adafruit */
    {0x239Au, 0x80F4u, "Adafruit", "Feather RP2040",     2000000u, UARTX_RESET_RP2040_BOOT, true, false, true},
    /* Raspberry Pi */
    {0x2E8Au, 0x0005u, "Raspberry Pi", "RP2040 MicroPython/CDC", 2000000u, UARTX_RESET_RP2040_BOOT, true, false, true},
    {0x2E8Au, 0x000Au, "Raspberry Pi", "Pico SDK USB CDC",       2000000u, UARTX_RESET_RP2040_BOOT, true, false, true},
    {0x2E8Au, 0x000Cu, "Raspberry Pi", "Debug Probe CMSIS-DAP",  3000000u, UARTX_RESET_DTR_PULSE,   true, false, true},
    {0x2E8Au, 0x000Fu, "Raspberry Pi", "RP2350 Pico 2 CDC",      2000000u, UARTX_RESET_RP2040_BOOT, true, false, true},
    /* Espressif */
    {0x303Au, 0x0002u, "Espressif", "ESP32-S2 Native USB",       2000000u, UARTX_RESET_ESP32, true, false, true},
    {0x303Au, 0x1001u, "Espressif", "ESP32-S3/C3/C6 USB-JTAG",   2000000u, UARTX_RESET_ESP32, true, false, true}
};

static uint32_t usb_key(uint16_t vid, uint16_t pid) {
    return ((uint32_t)vid << 16u) | (uint32_t)pid;
}

const uartx_usb_entry_t *uartx_usb_lookup(uint16_t vid, uint16_t pid) {
    uint32_t target = usb_key(vid, pid);
    size_t lo = 0u;
    size_t hi = sizeof(k_usb_db) / sizeof(k_usb_db[0]);
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2u;
        uint32_t k = usb_key(k_usb_db[mid].vid, k_usb_db[mid].pid);
        if (k == target) {
            return &k_usb_db[mid];
        }
        if (k < target) {
            lo = mid + 1u;
        } else {
            hi = mid;
        }
    }
    return NULL;
}

void uartx_usb_enrich_port(uartx_port_info_t *info) {
    if (info == NULL) {
        return;
    }
    const uartx_usb_entry_t *e = uartx_usb_lookup(info->vid, info->pid);
    if (e != NULL) {
        if (info->manufacturer[0] == '\0') {
            snprintf(info->manufacturer, sizeof(info->manufacturer), "%s", e->vendor_name);
        }
        snprintf(info->chip_name, sizeof(info->chip_name), "%s", e->chip_name);
        info->max_baud = e->max_baud;
        info->reset_profile = e->reset_profile;
        info->supports_custom_baud = e->supports_custom_baud;
        info->supports_hw_flow = e->supports_hw_flow;
        info->supports_dtr_rts = e->supports_dtr_rts;
        return;
    }
    info->max_baud = info->is_usb ? 1000000u : 115200u;
    info->reset_profile = info->is_usb ? UARTX_RESET_DTR_PULSE : UARTX_RESET_NONE;
    info->supports_custom_baud = info->is_usb;
    info->supports_hw_flow = !info->is_pty;
    info->supports_dtr_rts = !info->is_pty;
}
