/* PicoMEM clock : Date and time from the Internet (NTP), for the SD files and for DOS (PMTIME.COM) */
#pragma once
#include <stdbool.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

enum { PM_CLOCK_OFF = 0, PM_CLOCK_WAITING = 1, PM_CLOCK_OK = 2 };

typedef struct {
    uint16_t year;
    uint8_t  month, day, hour, min, sec, centi, wday;   // wday 0 : Sunday
} pm_clock_time_t;

/* zone : "UK", "+1 EU", "-5 US", "+5:30"... Hours from UTC, then the summer time rule. Empty : UTC */
void    pm_clock_start(const char *zone);
void    pm_clock_poll(bool online);             // Core 0 main loop only
uint8_t pm_clock_get(pm_clock_time_t *t);       // PM_CLOCK_xx, local time if PM_CLOCK_OK

uint32_t pm_clock_utc(void);                    // Seconds since 1970, 0 if not known

/* Used by the tests */
bool    pm_clock_zone(const char *zone, int32_t *offset_s, int *rule);
int32_t pm_clock_offset(uint32_t utc, int32_t offset_s, int rule);
#ifdef __cplusplus
}
#endif
