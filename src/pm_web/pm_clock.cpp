/* PicoMEM clock : Date and time from the Internet (NTP).
 * Runs in the Core 0 main loop only, like the rest of lwIP.
 */
#include "pm_clock.h"
#include <string.h>
#include <stdlib.h>
#include <time.h>
#include "pico/stdlib.h"
#include "lwip/udp.h"
#include "lwip/dns.h"
#include "../pm_libs/pico_rtc.h"

#define NTP_SERVER    "time.cloudflare.com"
#define NTP_PORT      123
#define NTP_LEN       48
#define NTP_TO_UNIX   2208988800u
#define ANSWER_MS     4000
#define RESYNC_MS     (6u * 3600u * 1000u)
#define TIME_MIN      1767225600u              // 1 Jan 2026 : An older time is wrong

enum { RULE_NONE, RULE_EU, RULE_US };

static bool started, have_time, waiting;
static int32_t zone_offset;
static int zone_rule;
static struct udp_pcb *pcb;
static ip_addr_t server;
static uint32_t next_ms, sent_ms, retry_ms;
static uint8_t cookie[8];                      // Sent in the request, the answer must return it
static uint64_t base_us;                       // Time since boot when UTC was base_utc
static uint32_t base_utc;

static uint32_t ms_now(void) { return to_ms_since_boot(get_absolute_time()); }
static uint64_t us_now(void) { return to_us_since_boot(get_absolute_time()); }

// ---- Dates ----

static int32_t days_from_civil(int y, int m, int d)      // Days since 1 Jan 1970
{
    y -= m <= 2;
    int era = y / 400, yoe = y - era * 400;
    int doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    return era * 146097 + yoe * 365 + yoe / 4 - yoe / 100 + doy - 719468;
}

static void civil(uint32_t t, pm_clock_time_t *o)
{
    uint32_t days = t / 86400u, s = t % 86400u;
    int z = (int)days + 719468, era = z / 146097, doe = z - era * 146097;
    int yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    int doy = doe - (365 * yoe + yoe / 4 - yoe / 100), mp = (5 * doy + 2) / 153;
    o->day = (uint8_t)(doy - (153 * mp + 2) / 5 + 1);
    o->month = (uint8_t)(mp < 10 ? mp + 3 : mp - 9);
    o->year = (uint16_t)(yoe + era * 400 + (o->month <= 2));
    o->hour = (uint8_t)(s / 3600u); o->min = (uint8_t)(s / 60u % 60u); o->sec = (uint8_t)(s % 60u);
    o->wday = (uint8_t)((days + 4) % 7);
    o->centi = 0;
}

static int32_t sunday(int year, int month, int nth)      // nth Sunday of the month, 0 : the last one
{
    if (nth) {
        int32_t d = days_from_civil(year, month, 1);
        return d + (7 - (d + 4) % 7) % 7 + (nth - 1) * 7;
    }
    int32_t d = days_from_civil(year, month, 31);        // March and October only
    return d - (d + 4) % 7;
}

int32_t pm_clock_offset(uint32_t utc, int32_t offset_s, int rule)
{
    if (rule == RULE_NONE) return offset_s;
    pm_clock_time_t t;
    civil(utc + (uint32_t)offset_s, &t);
    uint32_t from, to;
    if (rule == RULE_EU) {                                // At 1:00 UTC everywhere
        from = (uint32_t)sunday(t.year, 3, 0) * 86400u + 3600u;
        to   = (uint32_t)sunday(t.year, 10, 0) * 86400u + 3600u;
    } else {                                             // At 2:00 local time
        from = (uint32_t)sunday(t.year, 3, 2) * 86400u + 7200u - (uint32_t)offset_s;
        to   = (uint32_t)sunday(t.year, 11, 1) * 86400u + 3600u - (uint32_t)offset_s;
    }
    return offset_s + ((utc >= from && utc < to) ? 3600 : 0);
}

static char up(char c) { return (c >= 'a' && c <= 'z') ? (char)(c - 32) : c; }

static bool word(const char **p, const char *w)
{
    const char *s = *p;
    while (*w) if (up(*s++) != *w++) return false;
    if (*s && *s != ' ' && *s != '\t') return false;
    while (*s == ' ' || *s == '\t') s++;
    *p = s;
    return true;
}

bool pm_clock_zone(const char *zone, int32_t *offset_s, int *rule)
{
    const char *p = zone;
    *offset_s = 0; *rule = RULE_NONE;
    while (*p == ' ' || *p == '\t') p++;
    if (!*p) return true;
    if (word(&p, "UK")) { *rule = RULE_EU; return !*p; }
    if (word(&p, "UTC") || word(&p, "GMT")) { if (!*p) return true; }
    else if (!strncmp(p, "UTC", 3) || !strncmp(p, "GMT", 3)) p += 3;
    int sign = 1, h = 0, m = 0, n = 0;
    if (*p == '+' || *p == '-') sign = *p++ == '-' ? -1 : 1;
    for (; *p >= '0' && *p <= '9' && n < 3; n++) h = h * 10 + (*p++ - '0');
    if (!n || n > 2 || h > 14) return false;
    if (*p == ':') {
        p++;
        for (n = 0; *p >= '0' && *p <= '9' && n < 3; n++) m = m * 10 + (*p++ - '0');
        if (n != 2 || m > 59) return false;
    }
    if (*p && *p != ' ' && *p != '\t') return false;
    while (*p == ' ' || *p == '\t') p++;
    int r = RULE_NONE;
    if (word(&p, "EU")) r = RULE_EU; else if (word(&p, "US")) r = RULE_US;
    if (*p) return false;
    *offset_s = sign * (h * 3600 + m * 60);
    *rule = r;
    return true;
}

// ---- NTP ----

static void again(void)                        // Failed : 5s, 10s, 20s... up to 10 minutes
{
    waiting = false;
    next_ms = ms_now() + retry_ms;
    retry_ms = retry_ms >= 300000u ? 600000u : retry_ms * 2;
}

static uint32_t be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }

static void on_answer(void *arg, struct udp_pcb *u, struct pbuf *p, const ip_addr_t *from, u16_t port)
{
    (void)arg; (void)u;
    uint8_t a[NTP_LEN];
    bool ok = waiting && port == NTP_PORT && ip_addr_cmp(from, &server) && p->tot_len >= NTP_LEN &&
              pbuf_copy_partial(p, a, NTP_LEN, 0) == NTP_LEN;
    pbuf_free(p);
    if (!ok || memcmp(a + 24, cookie, 8) != 0) return;                    // Not the answer to our request
    if ((a[0] & 7) != 4 || (a[0] >> 6) == 3 || a[1] == 0 || a[1] > 15) return;   // Server not synchronized
    uint32_t utc = be32(a + 40) - NTP_TO_UNIX;                            // Also right after 2036
    if (utc < TIME_MIN) return;

    uint32_t trip_us = (ms_now() - sent_ms) * 1000u;
    uint32_t frac_us = (uint32_t)(((uint64_t)be32(a + 44) * 1000000u) >> 32);
    base_us = us_now() - frac_us - trip_us / 2;
    base_utc = utc;
    have_time = true;
    waiting = false;
    retry_ms = 5000;
    next_ms = ms_now() + RESYNC_MS;

    pm_clock_time_t t;
    pm_clock_get(&t);                          // Same clock for the date of the SD files
    struct tm tm = {};
    tm.tm_year = t.year - 1900; tm.tm_mon = t.month - 1; tm.tm_mday = t.day;
    tm.tm_hour = t.hour; tm.tm_min = t.min; tm.tm_sec = t.sec; tm.tm_wday = t.wday;
    pico_rtc_set_tm(&tm);
}

static void ask(void)
{
    struct pbuf *p = pbuf_alloc(PBUF_TRANSPORT, NTP_LEN, PBUF_RAM);
    if (!p) { again(); return; }
    uint64_t r = us_now() * 6364136223846793005ull + 1442695040888963407ull;
    memcpy(cookie, &r, 8);
    uint8_t q[NTP_LEN] = { 0x23 };             // Version 4, client
    memcpy(q + 40, cookie, 8);
    pbuf_take(p, q, NTP_LEN);
    sent_ms = ms_now();
    if (udp_sendto(pcb, p, &server, NTP_PORT) != ERR_OK) again();
    pbuf_free(p);
}

static void on_name(const char *name, const ip_addr_t *ip, void *arg)
{
    (void)name; (void)arg;
    if (!waiting) return;
    if (!ip) { again(); return; }
    server = *ip;
    ask();
}

void pm_clock_start(const char *zone)
{
    if (started) return;
    if (!pm_clock_zone(zone, &zone_offset, &zone_rule)) { zone_offset = 0; zone_rule = RULE_NONE; }
    pcb = udp_new();
    if (!pcb) return;
    udp_recv(pcb, on_answer, NULL);
    retry_ms = 5000;
    next_ms = ms_now();
    started = true;
}

void pm_clock_poll(bool online)
{
    if (!started || !online) return;
    uint32_t now = ms_now();
    if (waiting) {
        if (now - sent_ms >= ANSWER_MS * (ip_addr_isany(&server) ? 4u : 1u)) again();
        return;
    }
    if ((int32_t)(now - next_ms) < 0) return;
    waiting = true;
    sent_ms = now;
    ip_addr_set_zero(&server);
    err_t e = dns_gethostbyname(NTP_SERVER, &server, on_name, NULL);
    if (e == ERR_OK) ask();
    else if (e != ERR_INPROGRESS) again();
}

uint8_t pm_clock_get(pm_clock_time_t *t)
{
    memset(t, 0, sizeof *t);
    if (!started) return PM_CLOCK_OFF;
    if (!have_time) return PM_CLOCK_WAITING;
    uint64_t us = us_now() - base_us;
    uint32_t utc = base_utc + (uint32_t)(us / 1000000u);
    civil(utc + (uint32_t)pm_clock_offset(utc, zone_offset, zone_rule), t);
    t->centi = (uint8_t)(us % 1000000u / 10000u);
    return PM_CLOCK_OK;
}

uint32_t pm_clock_utc(void)
{
    return started && have_time ? base_utc + (uint32_t)((us_now() - base_us) / 1000000u) : 0;
}
