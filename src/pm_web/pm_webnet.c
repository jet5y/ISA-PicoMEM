/* PicoMEM web page : Connection of lwIP to the Wifi chip.
 * The driver interrupt only copies the received frames to a small ring.
 * lwIP itself runs in the Core 0 main loop only.
 */
#include "pm_webnet.h"
#include "web_server.h"
#include "pm_clock.h"
#include "pm_proxy.h"
#include "web_proxy.h"
#include "ne2000_backend.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "psram_cached.h"
#include "pico/cyw43_arch.h"
#include "hardware/sync.h"
#include "pico/multicore.h"
#include "lwip/init.h"
#include "lwip/netif.h"
#include "lwip/etharp.h"
#include "lwip/dhcp.h"
#include "netif/ethernet.h"
#include "lwip/timeouts.h"
#include "lwip/ip.h"

#define RX_SLOTS   16              // Power of 2
#define FRAME_SIZE 1520

static struct { uint16_t len; uint8_t data[FRAME_SIZE]; } rx_ring[RX_SLOTS];
static volatile uint32_t rx_head, rx_tail;     // head : IRQ, tail : main loop
static uint8_t tx_frame[FRAME_SIZE];
static struct netif web_if;
static volatile bool started, link_up;
unsigned char *pm_lwip_heap;                   // Work memory of lwIP, main loop only
volatile uint32_t pm_webnet_frames, pm_webnet_lost, pm_webnet_nomem, pm_webnet_downs, pm_webnet_txbad, pm_webnet_txlong;   // For the problem report
static volatile uint32_t our_ip;               // Network byte order, 0 if none

// Secure page helper : DOS reaches it at 192.0.2.1 (address reserved for examples, it never exists on a network)
#define DOS_QUEUE 8
static const uint8_t helper_ip[4] = { 192, 0, 2, 1 };
static struct netif dos_if;
static struct pbuf *dos_in[DOS_QUEUE];         // Main loop only
static uint8_t dos_head, dos_tail, dos_mac[6];
static bool dos_ready;
static volatile uint16_t out_ports[8];         // Local ports of the last connections of the helper
static volatile uint16_t live_ports[8];        // And of the ones in use now : a page can last longer than 8 pictures

u32_t sys_now(void) { return to_ms_since_boot(get_absolute_time()); }

bool pm_webnet_rx(const uint8_t *f, size_t len)
{
    if (!started || len < 42 || len > FRAME_SIZE) return false;
    bool only_us = false;
    if (f[12] == 0x08 && f[13] == 0x06) {
        // ARP : For both
    } else if (f[12] == 0x08 && f[13] == 0x00) {
        uint32_t dst;
        memcpy(&dst, f + 30, 4);
        if (our_ip && dst == our_ip) {
            // The router can give the same address to DOS (Same MAC address) : Keep only the frames of the web page,
            // and don't let lwIP refuse the TCP connections of DOS
            size_t ip = (size_t)(f[14] & 15) * 4, l4 = 14 + ip;
            bool first = !(f[20] & 0x1F) && !f[21];     // Not the next part of a fragmented packet
            if (f[23] == 6 && first && l4 + 4 <= len) {
                const uint16_t port = (uint16_t)(f[l4 + 2] << 8 | f[l4 + 3]);
                bool ours = port == 80;
                for (int i = 0; i < 8 && !ours; i++) ours = port && (port == out_ports[i] || port == live_ports[i]);
                if (!ours) return false;
                only_us = true;
            }
        }
        else {                                 // DHCP answer : For both, each one checks the request ID
            size_t udp = 14 + (size_t)(f[14] & 15) * 4;
            if (f[23] != 17 || udp + 8 > len || f[udp + 2] != 0 || f[udp + 3] != 68) return false;
        }
    } else return false;

    uint32_t h = rx_head;
    if (h - rx_tail < RX_SLOTS) {              // If full, the frame is lost and the browser sends it again
        rx_ring[h % RX_SLOTS].len = (uint16_t)len;
        memcpy(rx_ring[h % RX_SLOTS].data, f, len);
        __dmb();
        rx_head = h + 1;
        pm_webnet_frames++;
    } else pm_webnet_lost++;
    return only_us;
}

void pm_webnet_link(bool up) { if (link_up && !up) pm_webnet_downs++; link_up = up; }

static err_t link_output(struct netif *n, struct pbuf *p)
{
    (void)n;
    if (p->tot_len > FRAME_SIZE) return ERR_BUF;
    pbuf_copy_partial(p, tx_frame, p->tot_len, 0);
    uint32_t t = time_us_32();
    int bad = cyw43_send_ethernet(&cyw43_state, CYW43_ITF_STA, p->tot_len, tx_frame, false);   // Can wait up to 1s
    t = time_us_32() - t;
    if (t > pm_webnet_txlong) pm_webnet_txlong = t;
    if (bad) pm_webnet_txbad++;
    return bad ? ERR_IF : ERR_OK;
}

static void on_status(struct netif *n) { our_ip = ip4_addr_get_u32(netif_ip4_addr(n)); }

static err_t if_init(struct netif *n)
{
    n->name[0] = 'w'; n->name[1] = 'b';
    n->mtu = 1500;
    n->flags = NETIF_FLAG_BROADCAST | NETIF_FLAG_ETHARP | NETIF_FLAG_ETHERNET;
    n->output = etharp_output;
    n->linkoutput = link_output;
    netif_set_hostname(n, "PicoMEM");
    return ERR_OK;
}

void web_proxy_port(int slot, uint16_t port)
{
    static uint8_t at;
    live_ports[slot & 7] = port;
    out_ports[at++ & 7] = port;
}

bool pm_webnet_dos(const uint8_t *f, size_t len)
{
    if (!dos_ready || len < 34 || f[12] != 0x08 || f[13] != 0x00 || memcmp(f + 30, helper_ip, 4)) return false;
    if ((uint8_t)(dos_head - dos_tail) < DOS_QUEUE) {      // If full, DOS sends it again
        struct pbuf *p = pbuf_alloc(PBUF_RAW, (uint16_t)(len - 14), PBUF_RAM);
        if (p) {
            memcpy(dos_mac, f + 6, 6);
            pbuf_take(p, f + 14, (uint16_t)(len - 14));
            dos_in[dos_head++ % DOS_QUEUE] = p;
        }
    }
    return true;
}

static err_t dos_output(struct netif *n, struct pbuf *p, const ip4_addr_t *ip)
{
    (void)n; (void)ip;
    size_t len = p->tot_len + 14u;
    if (len > FRAME_SIZE) return ERR_BUF;
    memcpy(tx_frame, dos_mac, 6);
    memcpy(tx_frame + 6, "\x02PMWEB", 6);
    tx_frame[12] = 0x08; tx_frame[13] = 0x00;
    pbuf_copy_partial(p, tx_frame + 14, p->tot_len, 0);
    if (len < 60) { memset(tx_frame + len, 0, 60 - len); len = 60; }
    cyw43_arch_lwip_begin();                   // The Wifi driver also gives frames to DOS, from its interrupt
    ne2000_deliver_rx(tx_frame, (uint16_t)len);
    cyw43_arch_lwip_end();
    return ERR_OK;
}

static err_t dos_init(struct netif *n)
{
    n->name[0] = 'd'; n->name[1] = 's';
    n->mtu = 1500;
    n->output = dos_output;
    return ERR_OK;
}

static void dos_start(void)
{
    ip4_addr_t ip, mask, gw;
    IP4_ADDR(&ip, 192, 0, 2, 1); IP4_ADDR(&mask, 255, 255, 255, 0); ip4_addr_set_zero(&gw);
    if (!netif_add(&dos_if, &ip, &mask, &gw, NULL, dos_init, ip_input)) return;
    netif_set_up(&dos_if); netif_set_link_up(&dos_if);
    dos_ready = pm_proxy_start(&dos_if);
}

bool pm_webnet_start(const uint8_t mac[6], const char *password, const char *zone)
{
    if (started || !password[0]) return false;
    pm_lwip_heap = psc_calloc(1, MEM_SIZE + 128);
    if (!pm_lwip_heap) pm_lwip_heap = calloc(1, MEM_SIZE + 128);     // PSRAM not usable
    if (!pm_lwip_heap) return false;
    lwip_init();
    web_if.hwaddr_len = 6;
    memcpy(web_if.hwaddr, mac, 6);
    if (!netif_add_noaddr(&web_if, NULL, if_init, ethernet_input)) return false;
    netif_set_default(&web_if);
    netif_set_status_callback(&web_if, on_status);
    netif_set_up(&web_if);
    if (dhcp_start(&web_if) != ERR_OK || !web_server_start(password)) return false;
    pm_clock_start(zone);
    dos_start();
    __dmb();
    started = true;
    return true;
}

void pm_webnet_poll(void)
{
    if (!started) return;
    bool up = link_up;
    if (up != (bool)netif_is_link_up(&web_if)) {
        if (up) netif_set_link_up(&web_if); else netif_set_link_down(&web_if);
    }
    // Several frames per main loop turn, but a PC command does not wait for them
    for (int i = 0; i < 4 && rx_tail != rx_head && (!i || !multicore_fifo_rvalid()); i++) {
        uint32_t t = rx_tail;
        __dmb();
        uint16_t len = rx_ring[t % RX_SLOTS].len;
        struct pbuf *p = pbuf_alloc(PBUF_RAW, len, PBUF_POOL);
        if (!p) pm_webnet_nomem++;
        else {
            pbuf_take(p, rx_ring[t % RX_SLOTS].data, len);
            if (web_if.input(p, &web_if) != ERR_OK) pbuf_free(p);
        }
        __dmb();
        rx_tail = t + 1;
    }
    while (dos_tail != dos_head) {
        struct pbuf *p = dos_in[dos_tail++ % DOS_QUEUE];
        if (dos_if.input(p, &dos_if) != ERR_OK) pbuf_free(p);
    }
    sys_check_timeouts();
    if (dos_ready) pm_proxy_poll();
    pm_clock_poll(up && our_ip);
    web_server_poll();
}

bool pm_webnet_ip(char *text, size_t size)
{
    uint32_t ip = our_ip;
    if (!started || !link_up || !ip) return false;
    const uint8_t *b = (const uint8_t *)&ip;
    snprintf(text, size, "%u.%u.%u.%u", b[0], b[1], b[2], b[3]);
    return true;
}
