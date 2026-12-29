// Settings changed from the web page and used at the next start of the PC : memory, network card, fast start, clock
#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint8_t  pmram, psram, ems_port, ems_addr;      // As in PMCFG_t
    uint16_t net_port;
    uint8_t  net_irq, fast, rtc;
    uint16_t cd_port;                                    // CD drive : 0 (Off), 0x250, 0x260, 0x270
} pm_setcfg_t;

typedef enum { ST_CFG_OK = 0, ST_CFG_BAD, ST_CFG_PSRAM, ST_CFG_EMS, ST_CFG_PORT, ST_CFG_SD } pm_setcfg_res_t;

// Text like "1-1-0-0-300-3-1-0-250" : fast RAM, slower RAM, EMS port and address (index), network port and IRQ, fast start, clock, CD port
pm_setcfg_res_t pm_setcfg_set(const char *text);    // Saved now, used at the next start of the PC. The SD is enabled here
void pm_setcfg_text(bool next, char *text, size_t size);    // Used now, or after a restart
void pm_setcfg_map(char *text, size_t size);        // 64 blocks of 16 KB in hexadecimal, then the values needed to calculate a new map
void pm_setcfg_get(bool next, pm_setcfg_t *s);
void pm_setcfg_boot(void);                          // The PC starts : Before its BIOS code uses the settings

// Ports of the card already used by something else than the sound cards. what : the pm_setcfg_t to check
bool pm_setcfg_port_free(const pm_setcfg_t *s, uint16_t port, uint16_t size);
#ifdef __cplusplus
}
#endif
