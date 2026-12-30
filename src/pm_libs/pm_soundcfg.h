// Sound cards to start at each boot, saved in the file SOUND.CFG of the SD (Changed from the web page)
#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    char     card;      // 'n' None, 's' Sound Blaster, 'g' Gravis UltraSound
    uint16_t port;
    uint8_t  irq, dma;
    bool     midi, mt32;
    uint16_t cvx;       // Covox port, 0 : Off
    // Saved in PICOMEM.CFG, as in the PicoMEM setup menu. Port, 0 : Off
    bool     adlib;
    uint16_t cms, tdy, mmb;
} pm_soundcfg_t;

typedef enum { SC_OK = 0, SC_BAD, SC_IRQ_PM, SC_IRQ_NET, SC_START, SC_SD, SC_PORT } pm_soundcfg_res_t;

// Text like "s-220-5-1-1-0" : Card, port, IRQ, DMA, MIDI, MT-32, then "-378" for a Covox (SOUND.CFG).
// For the page, always with the Covox, then AdLib, CMS, Tandy and Mindscape : "s-220-5-1-1-0-0-1-0-2c0-0"
bool pm_soundcfg_parse(const char *text, pm_soundcfg_t *s);
void pm_soundcfg_text(char *text, size_t size);     // Saved settings
void pm_soundcfg_state(char *text, size_t size);    // What is running now
bool pm_soundcfg_enabled(void);                     // false : Sound Off in the BIOS menu

void pm_soundcfg_load(void);                        // The SD must be enabled
void pm_soundcfg_boot(bool start);                  // true : at the devices init, false : when the PicoMEM IRQ is known
pm_soundcfg_res_t pm_soundcfg_set(const char *text);   // Check, start and save
bool pm_soundcfg_port_free(uint16_t port, uint16_t size);   // Not used by the saved sound cards
#ifdef __cplusplus
}
#endif
