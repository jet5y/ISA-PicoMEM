/* PicoMEM web page : Connection of lwIP to the Wifi chip.
 * The driver interrupt only copies the received frames to a small ring.
 * lwIP itself runs in the Core 0 main loop only.
 */
#include "pm_webnet.h"
#include "web_server.h"
#include "pm_clock.h"
#include <stdio.h>
#include <string.h>
#include "pico/cyw43_arch.h"
#include "hardware/sync.h"
#include "pico/multicore.h"
#include "lwip/init.h"
#include "lwip/netif.h"
#include "lwip/etharp.h"
#include "lwip/dhcp.h"
#include "netif/ethernet.h"
#include "lwip/timeouts.h"

#define RX_SLOTS   16              // Power of 2
#define FRAME_SIZE 1520

static struct { uint16_t len; uint8_t data[FRAME_SIZE]; } rx_ring[RX_SLOTS];
static volatile uint32_t rx_head, rx_tail;     // head : IRQ, tail : main loop
static uint8_t tx_frame[FRAME_SIZE];
static struct netif web_if;
static volatile bool started, link_up;
volatile uint32_t pm_webnet_frames, pm_webnet_lost, pm_webnet_nomem, pm_webnet_downs, pm_webnet_txbad, pm_webnet_txlong;   // For the problem report
static volatile uint32_t our_ip;               // Network byte order, 0 if none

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
                if (f[l4 + 2] != 0 || f[l4 + 3] != 80) return false;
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

bool pm_webnet_start(const uint8_t mac[6], const char *password, const char *zone)
{
    if (started || !password[0]) return false;
    lwip_init();
    web_if.hwaddr_len = 6;
    memcpy(web_if.hwaddr, mac, 6);
    if (!netif_add_noaddr(&web_if, NULL, if_init, ethernet_input)) return false;
    netif_set_default(&web_if);
    netif_set_status_callback(&web_if, on_status);
    netif_set_up(&web_if);
    if (dhcp_start(&web_if) != ERR_OK || !web_server_start(password)) return false;
    pm_clock_start(zone);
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
    sys_check_timeouts();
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
