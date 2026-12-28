/* Sound cards to start at each boot : File SOUND.CFG of the SD.
 * Not in PICOMEM.CFG : saving it would also save the floppy images changed for the session only.
 * All is called from the Core 0 main loop.
 */
#include <stdio.h>
#include <string.h>
#include "ff.h"
#include "../pm_debug.h"
#include "../pm_gvars.h"
#include "../pm_defines.h"
#include "../pm_boards/pmdev.h"
#include "../isa_devices/dev_sbdsp.h"
#include "../isa_devices/dev_gus.h"
#include "../isa_devices/dev_mpu.h"
#include "../audio_devices/dev_audiomix.h"
#include "pm_disk.h"
#include "pm_soundcfg.h"

#define SOUNDCFG_FILE "0:/SOUND.CFG"

extern uint8_t PM_sbdsp_OnOff(uint16_t state);      // pm_cmd.cpp
extern uint8_t PM_gus_OnOff(uint16_t state);
extern uint8_t PM_MPU_OnOff(uint8_t type, uint16_t state);

static pm_soundcfg_t cfg = { 'n', 0x220, 5, 1, false, false };
static bool cfg_present;                            // Without the file, nothing is changed at boot
static bool boot_pending;

static bool number(const char **p, unsigned base, unsigned *v)
{
    const char *t = *p;
    unsigned n = 0, digits = 0;
    for (; digits < 4; t++, digits++) {
        if (*t < '0' || *t > '9') break;
        n = n * base + (unsigned)(*t - '0');
    }
    if (!digits) return false;
    *p = t; *v = n;
    return true;
}

bool pm_soundcfg_parse(const char *t, pm_soundcfg_t *s)
{
    unsigned v[5];
    if (t[0] != 'n' && t[0] != 's' && t[0] != 'g') return false;
    s->card = *t++;
    for (int i = 0; i < 5; i++) {
        if (*t++ != '-') return false;
        if (!number(&t, i == 0 ? 16 : 10, &v[i])) return false;
    }
    if (*t) return false;
    if (v[0] != 0x220 && v[0] != 0x240) return false;     // Not 230 : The Ultrasound would use 330 too, as the MIDI
    if (v[1] != 3 && v[1] != 5 && v[1] != 7) return false;
    if (v[2] != 1 && v[2] != 3) return false;
    if (v[3] > 1 || v[4] > 1) return false;
    s->port = (uint16_t)v[0]; s->irq = (uint8_t)v[1]; s->dma = (uint8_t)v[2]; s->midi = v[3]; s->mt32 = v[4];
    return true;
}

static void to_text(const pm_soundcfg_t *s, char *text, size_t size)
{
    snprintf(text, size, "%c-%x-%u-%u-%u-%u", s->card, s->port, s->irq, s->dma, s->midi, s->mt32);
}

void pm_soundcfg_text(char *text, size_t size) { to_text(&cfg, text, size); }
bool pm_soundcfg_enabled(void) { return PM_Config->AudioOut != 0; }

void pm_soundcfg_load(void)
{
    static FIL f;                                   // Too big for the stack
    char t[24];
    UINT n = 0;
    pm_soundcfg_t s;
    cfg_present = false;
    if (f_open(&f, SOUNDCFG_FILE, FA_READ) != FR_OK) return;
    if (f_read(&f, t, sizeof t - 1, &n) != FR_OK) n = 0;
    f_close(&f);
    t[n] = 0;
    t[strcspn(t, "\r\n ")] = 0;
    if (!pm_soundcfg_parse(t, &s)) { PM_WARNING("[SND] SOUND.CFG not valid\n"); return; }
    cfg = s;
    cfg_present = true;
}

static pm_soundcfg_res_t check(const pm_soundcfg_t *s)
{
    if (s->card == 'n') return SC_OK;
    if (s->irq == BV_IRQ) return SC_IRQ_PM;
    if (PM_Config->EnableWifi != NET_NONE && s->irq == PM_Config->ne2000IRQ) return SC_IRQ_NET;
    return SC_OK;
}

static pm_soundcfg_res_t start(const pm_soundcfg_t *s)
{
    uint8_t err = 0;
    if (s->card != 'n' || s->midi) dev_audiomix_start();
    // Off first : They can use the same port
    if (s->card != 's') PM_sbdsp_OnOff(0);
    if (s->card != 'g') PM_gus_OnOff(0);
    if (s->card == 's') { err = dev_sbdsp_set_irq_dma(s->irq, s->dma); if (!err) err = PM_sbdsp_OnOff(s->port); }
    if (s->card == 'g') { err = PM_gus_OnOff(s->port); if (!err) err = dev_gus_set_irq_dma(s->irq, s->dma); }
    dev_mpu_define_renderer(s->mt32 ? 3 : 2);
    uint8_t merr = PM_MPU_OnOff(0, s->midi ? 0x330 : 0);
    if (err || merr) { PM_ERROR("[SND] Start error %d %d\n", err, merr); return SC_START; }
    return SC_OK;
}

void pm_soundcfg_boot(bool init)
{
    if (init) boot_pending = cfg_present && PM_Config->AudioOut;
    if (!boot_pending || !BV_IRQ) return;           // The PicoMEM IRQ is not known yet : Called again after
    boot_pending = false;
    if (check(&cfg) == SC_OK) start(&cfg);
      else PM_ERROR("[SND] SOUND.CFG : IRQ %d already used\n", cfg.irq);
}

pm_soundcfg_res_t pm_soundcfg_set(const char *text)
{
    static FIL f;                                   // Too big for the stack
    pm_soundcfg_t s;
    char t[24];
    UINT n = 0;
    if (!pm_soundcfg_parse(text, &s)) return SC_BAD;
    pm_soundcfg_res_t res = check(&s);
    if (res == SC_OK) res = start(&s);
    if (res != SC_OK) return res;
    to_text(&s, t, sizeof t);
    strcat(t, "\n");
    FRESULT fr = FR_NOT_READY;
    if (PM_EnableSD()) {
        fr = f_open(&f, SOUNDCFG_FILE, FA_WRITE | FA_CREATE_ALWAYS);
        if (fr == FR_OK) {
            fr = f_write(&f, t, strlen(t), &n);
            if (fr == FR_OK && n != strlen(t)) fr = FR_DENIED;
            FRESULT cl = f_close(&f);
            if (fr == FR_OK) fr = cl;
        }
    }
    PM_PICO_EnablePSRAM();
    if (fr != FR_OK) return SC_SD;
    cfg = s;
    cfg_present = true;
    return SC_OK;
}
