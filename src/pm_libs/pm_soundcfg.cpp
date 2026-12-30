/* Sound cards to start at each boot : File SOUND.CFG of the SD.
 * Not in PICOMEM.CFG : saving it would also save the floppy images changed for the session only.
 * All is called from the Core 0 main loop.
 */
#include <stdio.h>
#include <string.h>
#include <stddef.h>
#include "ff.h"
#include "../pm_debug.h"
#include "../pm_gvars.h"
#include "../pm_defines.h"
#include "../pm_boards/pmdev.h"
#include "../isa_devices/dev_sbdsp.h"
#include "../isa_devices/dev_gus.h"
#include "../isa_devices/dev_mpu.h"
#include "../isa_devices/dev_cms.h"
#include "../isa_devices/dev_tandy.h"
#include "../isa_devices/dev_mindscape.h"
#include "../isa_devices/dev_covox.h"
#include "../isa_devices/dev_adlib.h"
#include "../isa_devices/dev_cdrom_mke.h"
#include "../audio_devices/sbdsp/sbdsp.h"
#include "../audio_devices/dev_audiomix.h"
#include "pm_disk.h"
#include "pm_setcfg.h"
#include "pm_soundcfg.h"

#define SOUNDCFG_FILE "0:/SOUND.CFG"

extern uint8_t PM_sbdsp_OnOff(uint16_t state);      // pm_cmd.cpp
extern uint8_t PM_gus_OnOff(uint16_t state);
extern uint8_t PM_MPU_OnOff(uint8_t type, uint16_t state);
extern uint8_t PM_CMS_OnOff(uint16_t state);
extern uint8_t PM_TDY_OnOff(uint16_t state);
extern uint8_t PM_MMB_OnOff(uint16_t state);
extern uint8_t PM_CVX_OnOff(uint8_t type, uint16_t state);
extern void PM_Adlib_OnOff(uint16_t state);

static pm_soundcfg_t cfg = { 'n', 0x220, 5, 1, false, false, 0, false, 0, 0, 0 };
static bool cfg_present;                            // Without the file, nothing is changed at boot
static bool boot_pending;

static bool number(const char **p, unsigned base, unsigned *v)
{
    const char *t = *p;
    unsigned n = 0, digits = 0;
    for (; digits < 4; t++, digits++) {
        unsigned d = *t >= '0' && *t <= '9' ? (unsigned)(*t - '0') : *t >= 'a' && *t <= 'f' ? (unsigned)(*t - 'a') + 10u : 99u;
        if (d >= base) break;
        n = n * base + d;
    }
    if (!digits) return false;
    *p = t; *v = n;
    return true;
}

static bool in_list(unsigned v, const uint16_t *l, unsigned n)
{
    if (!v) return true;                            // Off
    while (n--) if (*l++ == v) return true;
    return false;
}
#define IN_LIST(v, l) in_list(v, l, sizeof l / sizeof l[0])

static const uint16_t cvx_ports[] = { 0x378, 0x278 };
static const uint16_t cms_ports[] = { 0x210, 0x220, 0x230, 0x240, 0x250, 0x260 };     // As in the PicoMEM setup menu
static const uint16_t tdy_ports[] = { 0x2C0, 0x1E0, 0x0C0 };
static const uint16_t mmb_ports[] = { 0x300, 0x220, 0x2F0, 0x310, 0x320 };

static uint16_t port_or(uint16_t v, uint16_t def) { return v == 1 ? def : v; }        // 1 : Default port

// The cards of PICOMEM.CFG
static void from_config(pm_soundcfg_t *s)
{
    s->adlib = PM_Config->Adlib != 0;
    s->cms = port_or(PM_Config->CMSPort, 0x220);
    s->tdy = port_or(PM_Config->TDYPort, 0x2C0);
    s->mmb = port_or(PM_Config->MMBPort, 0x300);
}

// Text of the page : more values
static bool parse_page(const char *t, pm_soundcfg_t *s)
{
    char head[32];
    unsigned v[4];
    const char *p = t;
    for (int i = 0; i < 7; i++, p++) {              // End of the Covox port
        p = strchr(p, '-');
        if (!p) return false;
    }
    size_t n = (size_t)(p - 1 - t);
    if (n >= sizeof head) return false;
    memcpy(head, t, n);
    head[n] = 0;
    if (!pm_soundcfg_parse(head, s)) return false;
    for (int i = 0; i < 4; i++) {
        if (i && *p++ != '-') return false;
        if (!number(&p, 16, &v[i])) return false;
    }
    if (*p || v[0] > 1 || !IN_LIST(v[1], cms_ports) || !IN_LIST(v[2], tdy_ports) || !IN_LIST(v[3], mmb_ports)) return false;
    s->adlib = v[0]; s->cms = (uint16_t)v[1]; s->tdy = (uint16_t)v[2]; s->mmb = (uint16_t)v[3];
    return true;
}

bool pm_soundcfg_parse(const char *t, pm_soundcfg_t *s)
{
    unsigned v[5], cvx = 0;
    if (t[0] != 'n' && t[0] != 's' && t[0] != 'g') return false;
    s->card = *t++;
    for (int i = 0; i < 5; i++) {
        if (*t++ != '-') return false;
        if (!number(&t, i == 0 ? 16 : 10, &v[i])) return false;
    }
    if (*t == '-' && !number(&++t, 16, &cvx)) return false;
    if (*t || !IN_LIST(cvx, cvx_ports)) return false;
    if (v[0] != 0x220 && v[0] != 0x240) return false;     // Not 230 : The Ultrasound would use 330 too, as the MIDI
    if (v[1] != 3 && v[1] != 5 && v[1] != 7) return false;
    if (v[2] != 1 && v[2] != 3) return false;
    if (v[3] > 1 || v[4] > 1) return false;
    s->port = (uint16_t)v[0]; s->irq = (uint8_t)v[1]; s->dma = (uint8_t)v[2]; s->midi = v[3]; s->mt32 = v[4];
    s->cvx = (uint16_t)cvx;
    return true;
}

static void to_text(const pm_soundcfg_t *s, char *text, size_t size)
{
    int n = snprintf(text, size, "%c-%x-%u-%u-%u-%u", s->card, s->port, s->irq, s->dma, s->midi, s->mt32);
    if (s->cvx) snprintf(text + n, size - n, "-%x", s->cvx);
}

void pm_soundcfg_text(char *text, size_t size)
{
    from_config(&cfg);
    to_text(&cfg, text, size);
    size_t n = strlen(text);
    snprintf(text + n, size - n, "%s-%u-%x-%x-%x", cfg.cvx ? "" : "-0", cfg.adlib, cfg.cms, cfg.tdy, cfg.mmb);
}

// Sound devices now, also after a change by PMINIT : "port-IRQ-state" for each. State 0: Off, 1: On, 2: used by a program
void pm_soundcfg_state(char *text, size_t size)
{
    const uint16_t a = dev_audiomix.dev_active;
    const struct { bool on; uint16_t port; uint8_t irq; uint16_t mask; } d[] = {
        { dev_sbdsp_active, dev_sbdsp_baseport, sbdsp.irq, AD_SBDSP },
        { dev_gus.active, dev_gus.baseport, dev_gus_irq, AD_GUS },
        { dev_adlib.active, 0x388, 0, AD_ADLIB },
        { dev_mpu_installed(), 0x330, 0, AD_MPU },
        { dev_cvx.active, dev_cvx.baseport, 0, AD_CVX },
        { dev_cms.active, dev_cms.baseport, 0, AD_CMS },
        { dev_tdy.active, dev_tdy.baseport, 0, AD_TDY },
        { dev_mmb.active, dev_mmb.baseport, 0, AD_MMB },
        { dev_cdrom_mke.active, dev_cdrom_mke.baseport, 0, AD_CD },
    };
    size_t n = 0;
    text[0] = 0;
    for (auto &x : d) if (n + 14 < size)
        n += snprintf(text + n, size - n, "%s%x-%u-%u", n ? " " : "", x.on ? x.port : 0, x.on ? x.irq : 0, !x.on ? 0 : a & x.mask ? 2 : 1);
}

// Ports used by the cards. Zero : not used
typedef struct { uint16_t port, size; } range_t;
#define RANGES 8
static void ranges(const pm_soundcfg_t *s, range_t *u)
{
    const bool gus = s->card == 'g';
    u[0] = { (uint16_t)(s->card == 'n' ? 0 : s->port), 16 };
    u[1] = { (uint16_t)(gus ? s->port + 0x100 : 0), 16 };
    u[2] = { (uint16_t)(s->midi ? 0x330 : 0), 8 };
    u[3] = { s->cvx, 8 };
    u[4] = { s->cms, 16 };
    u[5] = { s->tdy, 8 };
    u[6] = { s->mmb, 8 };
    u[7] = { (uint16_t)(s->adlib || s->card == 's' ? 0x388 : 0), 8 };
}
static bool overlap(const range_t &a, uint16_t port, uint16_t size) { return a.port && a.port < port + size && port < a.port + a.size; }

bool pm_soundcfg_port_free(uint16_t port, uint16_t size)
{
    range_t u[RANGES];
    if (!PM_Config->AudioOut) return true;
    from_config(&cfg);
    ranges(&cfg, u);
    for (auto &x : u) if (overlap(x, port, size)) return false;
    return true;
}

// The ports must be free, now and after a restart
static bool ports_ok(const pm_soundcfg_t *s)
{
    range_t u[RANGES];
    pm_setcfg_t o;
    ranges(s, u);
    for (int i = 0; i < RANGES; i++) {
        if (!u[i].port) continue;
        for (int j = 0; j < i; j++) if (overlap(u[j], u[i].port, u[i].size)) return false;
        for (int next = 0; next < 2; next++) {
            pm_setcfg_get(next, &o);
            if (!pm_setcfg_port_free(&o, u[i].port, u[i].size)) return false;
        }
    }
    return true;
}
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
    if (s->card != 'n' || s->midi || s->cvx || s->adlib || s->cms || s->tdy || s->mmb) dev_audiomix_start();
    // The cards which stop or move free their port first
    if (dev_cms.active && dev_cms.baseport != s->cms) PM_CMS_OnOff(0);
    if (dev_tdy.active && dev_tdy.baseport != s->tdy) PM_TDY_OnOff(0);
    if (dev_mmb.active && dev_mmb.baseport != s->mmb) PM_MMB_OnOff(0);
    if (dev_cvx.active && dev_cvx.baseport != s->cvx) PM_CVX_OnOff(0, 0);
    // Off first : They can use the same port
    if (s->card != 's') PM_sbdsp_OnOff(0);
    if (s->card != 'g') PM_gus_OnOff(0);
    if (s->card == 's') { err = dev_sbdsp_set_irq_dma(s->irq, s->dma); if (!err) err = PM_sbdsp_OnOff(s->port); }
    if (s->card == 'g') { err = PM_gus_OnOff(s->port); if (!err) err = dev_gus_set_irq_dma(s->irq, s->dma); }
    dev_mpu_define_renderer(s->mt32 ? 3 : 2);
    uint8_t merr = PM_MPU_OnOff(0, s->midi ? 0x330 : 0);
    if (s->adlib) PM_Adlib_OnOff(1);
      else if (s->card != 's') PM_Adlib_OnOff(0);   // Part of the Sound Blaster
    if (s->cms && !dev_cms.active) err |= PM_CMS_OnOff(s->cms);
    if (s->tdy && !dev_tdy.active) err |= PM_TDY_OnOff(s->tdy);
    if (s->mmb && !dev_mmb.active) err |= PM_MMB_OnOff(s->mmb);
    if (s->cvx && !dev_cvx.active) err |= PM_CVX_OnOff(0, s->cvx);
    if (err || merr) { PM_ERROR("[SND] Start error %d %d\n", err, merr); return SC_START; }
    return SC_OK;
}

void pm_soundcfg_boot(bool init)
{
    if (init) boot_pending = cfg_present && PM_Config->AudioOut;
    if (!boot_pending || !BV_IRQ) return;           // The PicoMEM IRQ is not known yet : Called again after
    boot_pending = false;
    from_config(&cfg);
    if (check(&cfg) == SC_OK) start(&cfg);
      else PM_ERROR("[SND] SOUND.CFG : IRQ %d already used\n", cfg.irq);
}

pm_soundcfg_res_t pm_soundcfg_set(const char *text)
{
    static FIL f;                                   // Too big for the stack
    pm_soundcfg_t s;
    char t[24];
    UINT n = 0;
    if (!parse_page(text, &s)) return SC_BAD;
    pm_soundcfg_res_t res = check(&s);
    if (res == SC_OK && !ports_ok(&s)) res = SC_PORT;
    if (res == SC_OK) res = start(&s);
    if (res != SC_OK) return res;
    to_text(&s, t, sizeof t);
    strcat(t, "\n");
    FRESULT fr = FR_NOT_READY;
    const uint8_t adlib = s.adlib;
    // Sound chosen here also starts with the PC. Without any card, the switch of the setup menu does not change
    const uint8_t on = s.card != 'n' || s.midi || s.cvx || s.adlib || s.cms || s.tdy || s.mmb ? 1 : PM_Config->AudioOut;
    const pm_cfg_part_t part[] = {
        { offsetof(PMCFG_t, AudioOut), &on, 1 },
        { offsetof(PMCFG_t, Adlib),   &adlib, 1 },
        { offsetof(PMCFG_t, CMSPort), &s.cms, 2 },
        { offsetof(PMCFG_t, TDYPort), &s.tdy, 2 },
        { offsetof(PMCFG_t, MMBPort), &s.mmb, 2 } };
    PM_Config->AudioOut = on; PM_Config->Adlib = adlib; PM_Config->CMSPort = s.cms; PM_Config->TDYPort = s.tdy; PM_Config->MMBPort = s.mmb;
    if (PM_EnableSD() && pm_SaveConfigParts(part, sizeof part / sizeof part[0])) {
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
