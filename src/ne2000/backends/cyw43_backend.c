/*
 * NE2000 backend: CYW43 WiFi (Pico W).
 *
 * Extracted from ne2000.c so the DP8390 emulator stays board-agnostic.
 * This TU owns:
 *   - cyw43_arch / cyw43_state interaction
 *   - PM_Wifi struct usage (status, SSID, MAC)
 *   - cyw43_cb_process_ethernet()  (driver RX callback -> ne2000_deliver_rx)
 *   - link up/down stubs the CYW43 driver requires
 *   - the ne2000_backend vtable instance
 *
 * Bring-up entry points (PM_ConnectWifi, PM_RetryWifi, PM_Wifi_GetStatus)
 * remain available with the same prototypes as before so the rest of
 * the firmware (pm_cmd.cpp, BIOS menu) keeps working unchanged.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "pico/cyw43_arch.h"
#include "hardware/gpio.h"
#include "hardware/structs/io_bank0.h"
#include "pico/multicore.h"
#include "cyw43.h"
#include "cyw43_stats.h"

#include "ne2000.h"
#include "dev_ne2000.h"
#include "ne2000_backend.h"
#include "../pm_debug.h"
#include "pm_bluetooth_scan.h"
#include "../pm_defines.h"
#if PM_WEB
#include "pm_webnet.h"
#endif
#include "f_util.h"
#include "ff.h"

// -- These were ad-hoc constants in ne2000.c; kept verbatim. --
#define WLC_GET_RATE ( (uint32_t)12 )
#define WLC_GET_RSSI ( (uint32_t)127 )
#define IOCTL_GET_INTERFERENCE 0x1a6       // As in the newer driver versions
#define IOCTL_SET_INTERFERENCE 0x1a9

// Trim helper (was a static in ne2000.c).
static void cyw43be_trim(char *str) {
    int i = strlen(str) - 1;
    while (i >= 0 && (str[i] == '\r' || str[i] == '\n' || str[i] == ' ')) {
        str[i--] = '\0';
    }
}

// Read one line, the end of a too long line is skipped
static bool cyw43be_line(char *str, int size, FIL *f) {
    // Not f_gets : it keeps 4 bytes of the buffer for one UTF-8 character
    int n = 0;
    UINT rd;
    char c;
    bool any = false;
    while (f_read(f, &c, 1, &rd) == FR_OK && rd == 1) {
        any = true;
        if (c == '\n') break;
        if (n < size - 1) str[n++] = c;
    }
    str[n] = '\0';
    if (!any) return false;
    cyw43be_trim(str);
    return true;
}

static volatile bool link_up = false;

// Key of wifi.txt : 63 characters or 64 hexadecimal digits. PM_Wifi.WIFI_KEY is too small for it, and its size
// can't change : the BIOS reads the structure
static char wifi_key[65] = "";

// ---------------------------------------------------------------------------
// Public WiFi management API (formerly in ne2000.c)
// ---------------------------------------------------------------------------

static uint32_t status_long;               // Longest wait for the signal level, us

void PM_Wifi_GetStatus(void)
{
    uint32_t t0 = time_us_32();
    PM_Wifi.Status = cyw43_wifi_link_status(&cyw43_state, CYW43_ITF_STA);
    cyw43_ioctl(&cyw43_state, (uint32_t)WLC_GET_RSSI<<1,
                sizeof(PM_Wifi.rssi), (uint8_t*)&PM_Wifi.rssi, CYW43_ITF_STA);
    cyw43_ioctl(&cyw43_state, (uint32_t)WLC_GET_RATE<<1,
                sizeof(PM_Wifi.rate), (uint8_t*)&PM_Wifi.rate, CYW43_ITF_STA);
    t0 = time_us_32() - t0;
    if (t0 > status_long) status_long = t0;
    switch (PM_Wifi.Status) {
        case CYW43_LINK_DOWN:
            sprintf(PM_Wifi.StatusStr, " Err: Link Down"); break;
        case CYW43_LINK_JOIN:
        case CYW43_LINK_NOIP:
        case CYW43_LINK_UP:
#if PM_WEB
            {
                char ip[16];
                if (pm_webnet_ip(ip, sizeof ip)) {      // Address of the web page
                    snprintf(PM_Wifi.StatusStr, sizeof PM_Wifi.StatusStr, " Ok, %d dB %s", (int)PM_Wifi.rssi, ip);
                    break;
                }
            }
#endif
            sprintf(PM_Wifi.StatusStr, " Connected, Signal %d dB", PM_Wifi.rssi); break;
        case CYW43_LINK_FAIL:
            sprintf(PM_Wifi.StatusStr, " Err: Connection failed"); break;
        case CYW43_LINK_NONET:
            sprintf(PM_Wifi.StatusStr, " Err: SSID not found"); break;
        case CYW43_LINK_BADAUTH:
            sprintf(PM_Wifi.StatusStr, " Err: Authentication failure"); break;
        default:
            break;
    }
}

// After a loss of signal, cyw43_wifi_link_status() can stay to "Joined" for ever : only the link event tells it
bool PM_Wifi_Connected(void)
{
    return link_up && cyw43_wifi_link_status(&cyw43_state, CYW43_ITF_STA) > 0;
}

void PM_RetryWifi(void)
{
    const char *key = wifi_key[0] ? wifi_key : PM_Wifi.WIFI_KEY;
    cyw43_arch_wifi_connect_async(PM_Wifi.WIFI_SSID, key,
                                  key[0] ? CYW43_AUTH_WPA2_MIXED_PSK
                                                      : CYW43_AUTH_OPEN);
}

static uint32_t wake_lost;                 // Lost wake up calls, for the problem report

// From the main loop. When the chip has data, the interrupt of the driver turns itself off and asks for the background work.
// In the Pico SDK, this request is lost if it comes at the end of cyw43_thread_exit() : async_context lock_release() has
// already looked for work, and the low priority interrupt does nothing because the lock is still held.
// Then nothing is received any more until the next use of the driver : uploads stopped for seconds and were cut.
// The interrupt never stays off here if the request is not lost : the background work runs before the main loop.
void pm_wifi_watch(void)
{
    if (!link_up || (io_bank0_hw->proc0_irq_ctrl.inte[CYW43_PIN_WL_HOST_WAKE / 8] &
                     ((uint32_t)GPIO_IRQ_LEVEL_HIGH << (4 * (CYW43_PIN_WL_HOST_WAKE % 8))))) return;
    wake_lost++;
    cyw43_thread_enter();
    cyw43_thread_exit();                   // Does the waiting work
}

// For the problem report of the web page
int pm_wifi_report(char *b, int size)
{
    int32_t rssi = 0, rate = 0, mode = -1;
    if (!link_up) return snprintf(b, size, "Wi-Fi: not connected\n");
    cyw43_ioctl(&cyw43_state, (uint32_t)WLC_GET_RSSI<<1, sizeof rssi, (uint8_t*)&rssi, CYW43_ITF_STA);
    cyw43_ioctl(&cyw43_state, (uint32_t)WLC_GET_RATE<<1, sizeof rate, (uint8_t*)&rate, CYW43_ITF_STA);
    cyw43_ioctl(&cyw43_state, IOCTL_GET_INTERFERENCE, sizeof mode, (uint8_t*)&mode, CYW43_ITF_STA);
    int n = snprintf(b, size, "Wi-Fi: signal %ld dB, rate %ld, interference mode %ld", (long)rssi, (long)rate / 2, (long)mode);
#if PM_WEB
    n += snprintf(b + n, size - n, ", frames %lu, lost %lu, no memory %lu, link lost %lu, not sent %lu, longest send %lu us, longest status %lu us",
                  (unsigned long)pm_webnet_frames, (unsigned long)pm_webnet_lost, (unsigned long)pm_webnet_nomem, (unsigned long)pm_webnet_downs,
                  (unsigned long)pm_webnet_txbad, (unsigned long)pm_webnet_txlong, (unsigned long)status_long);
    pm_webnet_txlong = 0; status_long = 0;
#endif
    n += snprintf(b + n, size - n, ", lost wake up calls %lu\n", (unsigned long)wake_lost);
    return n;
}

// 1 : Do not start the Wifi/Bluetooth chip if there is no wifi.txt and Bluetooth is Off
#define PM_WIFI_NEEDS_CFG 1

uint8_t PM_ConnectWifi(void)
{
    FIL WifiConfigFile;
    FRESULT fr;

    // Off by default : Starting Bluetooth froze the Core 0 at some cold boots
    bool bt_on = PM_Config->EnableBT == 1;

#if PM_WIFI_NEEDS_CFG
    if (!bt_on && f_stat("Wifi.txt", NULL) != FR_OK) {
        sprintf(PM_Wifi.StatusStr, "Off (No wifi.txt)");
        return 2;
    }
#endif

    PM_INFO("cyw43_arch_init();\n");
    int cyw43_err = cyw43_arch_init();
    if (cyw43_err != 0) {
        PM_ERROR("Init failed: %d\n", cyw43_err);
        sprintf(PM_Wifi.StatusStr, "Init failed: %d\n", cyw43_err);
        return 1;
    }
#if PM_WIFI_LED
    cyw43_arch_gpio_put(CYW43_WL_GPIO_LED_PIN, 1);
#endif

    PM_INFO("cyw43_arch_enable_sta_mode();\n");
    cyw43_arch_enable_sta_mode();
    if (bt_on && !pm_bluetooth_scan_init()) {
        PM_ERROR("[BT] Scanner initialization failed\n");
    }
    cyw43_wifi_set_up(&cyw43_state, CYW43_ITF_STA, true, CYW43_COUNTRY_CANADA);
    // The default mode of the chip (4, with noise reduction) can make the receiver deaf during long transfers.
    // Use 3, as proposed for the Pico SDK (raspberrypi/pico-sdk #3282)
    uint32_t interference = 3;
    cyw43_ioctl(&cyw43_state, IOCTL_SET_INTERFERENCE, sizeof interference, (uint8_t *)&interference, CYW43_ITF_STA);
    cyw43_wifi_get_mac(&cyw43_state, CYW43_ITF_STA, (uint8_t *)&PM_Wifi.cyw43_mac);

    if ((PM_Wifi.cyw43_mac[0] == 0) && (PM_Wifi.cyw43_mac[1] == 0) &&
        (PM_Wifi.cyw43_mac[2] == 0) && (PM_Wifi.cyw43_mac[3] == 0)) {
        PM_ERROR("No MAC > Not initialized\n");
        sprintf(PM_Wifi.StatusStr, "No MAC > Not initialized\n");
        return 1;
    }

    PM_INFO("[WIFI] MAC Address: %02X.%02X.%02X.%02X.%02X.%02X\n\r",
            PM_Wifi.cyw43_mac[0], PM_Wifi.cyw43_mac[1], PM_Wifi.cyw43_mac[2],
            PM_Wifi.cyw43_mac[3], PM_Wifi.cyw43_mac[4], PM_Wifi.cyw43_mac[5]);

    fr = f_open(&WifiConfigFile, "Wifi.txt", FA_OPEN_EXISTING | FA_READ);
    if (FR_OK != fr) {
        PM_ERROR("Can't open wifi.txt %d\n", fr);
        sprintf(PM_Wifi.StatusStr, "Can't open wifi.txt");
        return 2;
    }
    PM_Wifi.WIFI_KEY[0] = '\0';
    char web_password[64] = "";              // Third line, no web page if missing
    char time_zone[24] = "";                 // Fourth line, UTC if missing (pm_clock.h)
    bool got_ssid = cyw43be_line(PM_Wifi.WIFI_SSID, sizeof PM_Wifi.WIFI_SSID,
                                 &WifiConfigFile);
    if (got_ssid && cyw43be_line(wifi_key, sizeof wifi_key, &WifiConfigFile)) {
        if (cyw43be_line(web_password, sizeof web_password, &WifiConfigFile))
            cyw43be_line(time_zone, sizeof time_zone, &WifiConfigFile);
    }
    f_close(&WifiConfigFile);
    if (got_ssid) {
        cyw43be_trim(PM_Wifi.WIFI_SSID);
        snprintf(PM_Wifi.WIFI_KEY, sizeof PM_Wifi.WIFI_KEY, "%s", wifi_key);
        if (strlen(PM_Wifi.WIFI_SSID)) {
            uint32_t auth = PM_Wifi.WIFI_KEY[0] ? CYW43_AUTH_WPA2_MIXED_PSK
                                                : CYW43_AUTH_OPEN;
            PM_INFO("[WIFI] Joining SSID: %s (%s)\n", PM_Wifi.WIFI_SSID,
                    PM_Wifi.WIFI_KEY[0] ? "secured" : "open");
            (void)cyw43_arch_wifi_connect_async(PM_Wifi.WIFI_SSID, wifi_key,
                                                auth);
            sleep_us(1000);  // tiny gap before changing power-save mode
            cyw43_wifi_pm(&cyw43_state, CYW43_NO_POWERSAVE_MODE);
#if PM_WEB
            pm_webnet_start(PM_Wifi.cyw43_mac, web_password, time_zone);
#endif
        } else {
            PM_ERROR("[WIFI] Missing SSID");
            sprintf(PM_Wifi.StatusStr, "Missing SSID");
            return 3;
        }
    } else {
#if PM_PRINTF
        PM_ERROR("WIFI Configuration file Error.");
#endif
        sprintf(PM_Wifi.StatusStr, "Configuration file Error");
        return 4;
    }
    return 0;
}

// ---------------------------------------------------------------------------
// CYW43 driver hooks (the lwIP-less shim left by the original code)
// ---------------------------------------------------------------------------

#define NOLWIP
#ifdef NOLWIP
// Linker stub when lwIP is not pulled in.
#if !PM_WEB
uint16_t pbuf_copy_partial(void *buf, void *dataptr, uint16_t len, uint16_t offset)
{
    (void)buf; (void)dataptr; (void)len; (void)offset;
    return 0;
}
#endif

void cyw43_cb_tcpip_set_link_up(cyw43_t *self, int itf) {
    (void)self; (void)itf;
#if PM_PRINTF
    PM_INFO("Link Up\n");
#endif
    link_up = true;
#if PM_WEB
    pm_webnet_link(true);
#endif
#if PM_WIFI_LED
    cyw43_arch_gpio_put(CYW43_WL_GPIO_LED_PIN, link_up);
#endif
}

void cyw43_cb_tcpip_set_link_down(cyw43_t *self, int itf) {
    (void)self; (void)itf;
#if PM_PRINTF
    PM_INFO("Link Down\n");
#endif
    link_up = false;
#if PM_WEB
    pm_webnet_link(false);
#endif
#if PM_WIFI_LED
    cyw43_arch_gpio_put(CYW43_WL_GPIO_LED_PIN, link_up);
#endif
}
#endif

// CYW43 driver -> NE2000 emulator. Push-model RX delivery.
void cyw43_cb_process_ethernet(void *cb_data, int itf, size_t len, const uint8_t *buf)
{
    (void)cb_data; (void)itf;
#if PM_WEB
    if (!pm_webnet_rx(buf, len))
#endif
    ne2000_deliver_rx(buf, (uint16_t)len);
    CYW43_STAT_INC(PACKET_IN_COUNT);
}

// ---------------------------------------------------------------------------
// Backend vtable
// ---------------------------------------------------------------------------

static void cyw43be_send(const uint8_t *frame, uint16_t len)
{
#if PM_WEB
    if (pm_webnet_dos(frame, len)) return;
#endif
    cyw43_send_ethernet(&cyw43_state, CYW43_ITF_STA,
                        len, frame, false);
}

ne2000_backend_t ne2000_backend = {
    .name = "CYW43",
    .send = cyw43be_send,
    .poll = NULL,   // CYW43 is push-model via cyw43_cb_process_ethernet
};
