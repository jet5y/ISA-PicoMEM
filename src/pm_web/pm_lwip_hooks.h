// The Pico and the DOS network driver use the same MAC address. A DHCP client ID
// is added to the Pico requests, for the router to give it its own IP address.
#pragma once
#include "lwip/prot/dhcp.h"
#include "lwip/netif.h"
#include <string.h>

static inline void pm_dhcp_client_id(struct netif *netif, struct dhcp_msg *msg, u16_t *len)
{
    u8_t *o = (u8_t *)msg->options + *len;
    o[0] = 61; o[1] = 10; o[2] = 0;          // Client ID, length, type 0 : Not a hardware address
    memcpy(o + 3, "PMW", 3);
    memcpy(o + 6, netif->hwaddr, 6);
    *len = (u16_t)(*len + 12);
}
#define LWIP_HOOK_DHCP_APPEND_OPTIONS(netif, dhcp, state, msg, msg_type, len_ptr) \
    pm_dhcp_client_id(netif, msg, len_ptr)
