/* PicoMEM secure page helper : memory, stack, clock and random numbers for web_proxy.c and proxy_tls.c */
#include "pm_proxy.h"
#include "web_proxy.h"
#include "proxy_tls.h"
#include "pm_clock.h"
#include <stdio.h>
#include <string.h>
#include "pico/stdlib.h"
#include "pico/rand.h"
#include "pico/multicore.h"
#include "psram_cached.h"
#include "lwip/tcp.h"

// The stack of the Core 0 is only 4 KB : not enough to check the certificates
#define STACK_WORDS 2304u
static uint32_t __attribute__((aligned(8))) stack[STACK_WORDS];

static void __attribute__((naked, noinline)) call_on(void (*f)(void), void *top)
{
    __asm volatile(
        "push {r4, r5, r6, lr}\n"
        "mrs r5, msplim\n"
        "mov r4, sp\n"
        "movs r6, #0\n"
        "msr msplim, r6\n"
        "mov sp, r1\n"
        "blx r0\n"
        "mov sp, r4\n"
        "msr msplim, r5\n"
        "pop {r4, r5, r6, pc}\n");
}

void *px_malloc(size_t n) { void *p; while (!(p = psc_malloc(n)) && web_proxy_spare()) {} return p; }
void *px_calloc(size_t n, size_t size) { void *p; while (!(p = psc_calloc(n, size)) && web_proxy_spare()) {} return p; }
void  px_free(void *p) { psc_free(p); }
uint32_t px_utc(void) { return pm_clock_utc(); }
int64_t px_ms(void) { return (int64_t)(time_us_64() / 1000u); }
bool web_proxy_hurry(void) { return multicore_fifo_rvalid(); }

bool web_proxy_unsent(struct tcp_pcb *pcb) { return pcb->unsent != NULL; }

int web_proxy_line(struct tcp_pcb *p, char *b, size_t size)
{
    return snprintf(b, size, "window %u, on the way %lu%s%s, asked %u times (step %u), sent again %u times (every %d), congestion %u, queue %u",
                    (unsigned)p->snd_wnd, (unsigned long)(p->snd_nxt - p->lastack), p->unsent ? ", unsent" : "", p->unacked ? ", not confirmed" : "",
                    (unsigned)p->persist_probe, (unsigned)p->persist_backoff, (unsigned)p->nrtx, (int)p->rto, (unsigned)p->cwnd, (unsigned)p->snd_queuelen);
}

// lwIP waits longer each time, up to a minute : if the message of DOS about new space was lost then MicroWeb gives up first
void web_proxy_nudge(struct tcp_pcb *p)
{
    if (p->persist_backoff > 0) { p->persist_backoff = 1; p->persist_cnt = 3; p->persist_probe = 0; }
    else if (p->unacked && p->rtime >= 0) { if (p->nrtx > 3) p->nrtx = 3; p->rtime = p->rto; }
}

size_t web_proxy_room(struct tcp_pcb *pcb)
{
    const uint32_t sent = pcb->snd_lbb - pcb->lastack;       // Not confirmed yet
    return pcb->snd_wnd > sent ? pcb->snd_wnd - sent : 0;
}

bool px_random(uint8_t *b, size_t n)
{
    while (n) {
        const uint64_t r = get_rand_64();
        const size_t k = n < sizeof r ? n : sizeof r;
        memcpy(b, &r, k);
        b += k; n -= k;
    }
    return true;
}

bool pm_proxy_start(struct netif *dos)
{
    for (size_t i = 0; i < STACK_WORDS; i++) stack[i] = 0xC5C5C5C5u;
    return psc_start() && web_proxy_start(dos);
}

void pm_proxy_poll(void) { if (web_proxy_busy()) call_on(web_proxy_poll, stack + STACK_WORDS); }

int pm_proxy_report(char *b, size_t size)
{
    size_t left = 0;
    while (left < STACK_WORDS && stack[left] == 0xC5C5C5C5u) left++;
    int n = psc_report(b, size);
    if (n < 0 || (size_t)n >= size) return n;
    n += web_proxy_report(b + n, size - (size_t)n);
    if ((size_t)n < size) n += snprintf(b + n, size - (size_t)n, "Helper stack: %u bytes never used of %u\n", (unsigned)(left * 4), (unsigned)sizeof stack);
    return n;
}
