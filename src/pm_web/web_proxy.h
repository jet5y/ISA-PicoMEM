/* PicoMEM secure page helper : HTTP proxy for the DOS browsers (MicroWeb : SET HTTP_PROXY=192.0.2.1:8080).
 * DOS asks for a http page, the PicoMEM gets it with https if the site needs it. */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
#define PROXY_PORT 8080u
struct netif;
bool web_proxy_start(struct netif *dos);     // Listens for DOS only
void web_proxy_poll(void);                   // From the main loop, on a stack of 8 KB or more
bool web_proxy_busy(void);
bool web_proxy_spare(void);                  // There is no memory left : true if some was made free, try again
int  web_proxy_report(char *b, size_t size);

// Given by the platform, with those of proxy_tls.h
void web_proxy_port(int slot, uint16_t port);   // The connection to a site in this slot (0 to 7) will use this local port
bool web_proxy_hurry(void);                  // The PC waits for something else
struct tcp_pcb;
bool web_proxy_unsent(struct tcp_pcb *pcb);   // Something waits for space at the other side
int  web_proxy_line(struct tcp_pcb *pcb, char *b, size_t size);  // For the report : why does DOS get nothing
void web_proxy_nudge(struct tcp_pcb *pcb);                       // Asks now if there is space again, or sends again
size_t web_proxy_room(struct tcp_pcb *pcb);   // Free space of the program at the other side, after all that was sent
#ifdef __cplusplus
}
#endif
