/* Settings changed from the web page, used at the next start of the PC.
 * The PC and the emulated devices read PM_Config at any time, so it is not changed while the PC runs :
 * the new values are saved in PICOMEM.CFG (For a power off) and kept here until the PC starts again.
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
#include "../isa_devices/dev_memory.h"
#include "pm_disk.h"
#include "pm_soundcfg.h"
#include "pm_setcfg.h"

#define PM_IOBASEPORT 0x2A0                         // As in picomem.cpp

static pm_setcfg_t next_cfg;
static bool pending;

static void live(pm_setcfg_t *s)
{
    s->pmram = PM_Config->PMRAM_Ext;     s->psram = PM_Config->PSRAM_Ext;
    s->ems_port = PM_Config->EMS_Port;   s->ems_addr = PM_Config->EMS_Addr;
    s->net_port = PM_Config->ne2000Port; s->net_irq = PM_Config->ne2000IRQ;
    s->fast = PM_Config->FastBoot;       s->rtc = PM_Config->UseRTC;
    s->cd_port = PM_Config->MKE_Port;
}

void pm_setcfg_get(bool next, pm_setcfg_t *s) { if (next && pending) *s = next_cfg; else live(s); }

void pm_setcfg_text(bool next, char *t, size_t size)
{
    pm_setcfg_t s;
    pm_setcfg_get(next, &s);
    snprintf(t, size, "%u-%u-%u-%u-%x-%u-%u-%u-%x", s.pmram, s.psram, s.ems_port, s.ems_addr, s.net_port, s.net_irq, s.fast, s.rtc, s.cd_port);
}

static bool psram_ok(void) { return BV_PSRAMInit < 0xF0; }   // Same test as the BIOS

void pm_setcfg_map(char *t, size_t size)
{
    if (size < 160) { *t = 0; return; }
    for (int i = 0; i < 64; i++, t += 2) snprintf(t, 3, "%02x", PM_Config->MEM_Map[i]);
    snprintf(t, size - 128, "-%u-%u-%u-%u-%u-%u-%u-%u", PM_Config->IgnoreAB == 1, PM_Config->Max_Conv == 1, PM_Config->B_MAX_PMRAM,
             psram_ok(), PC_MEM + 256u * PC_MEM_H, BV_PC_Model, BV_TdyRAM, PC_EXTMEM == 0x5555 ? 0xFFFF : PC_EXTMEM);
}

bool pm_setcfg_port_free(const pm_setcfg_t *s, uint16_t port, uint16_t n)
{
    struct { uint16_t port, size; } u[] = {
        { PM_IOBASEPORT, 8 },
        { (uint16_t)(s->ems_port && s->ems_port < EMS_PORT_NB ? EMS_Port_List[s->ems_port] << 3 : 0), 8 },
        { s->net_port, 32 },
        { (uint16_t)(s->rtc ? 0x2C0 : 0), 32 },
        { s->cd_port, 8 } };
    for (auto &x : u) if (x.port && port < x.port + x.size && x.port < port + n) return false;
    return true;
}

static bool number(const char **p, unsigned base, unsigned *v)
{
    const char *t = *p;
    unsigned n = 0, digits = 0;
    for (; digits < 3; t++, digits++) {
        unsigned d = *t >= '0' && *t <= '9' ? (unsigned)(*t - '0') : *t >= 'a' && *t <= 'f' ? (unsigned)(*t - 'a') + 10u : 99u;
        if (d >= base) break;
        n = n * base + d;
    }
    if (!digits) return false;
    *p = t; *v = n;
    return true;
}

static pm_setcfg_res_t check(const char *t, pm_setcfg_t *s)
{
    unsigned v[9];
    pm_setcfg_t now;
    live(&now);
    for (int i = 0; i < 9; i++) {
        if (i && *t++ != '-') return ST_CFG_BAD;
        if (!number(&t, i == 4 || i == 8 ? 16 : 10, &v[i])) return ST_CFG_BAD;
    }
    if (*t || v[0] > 1 || v[1] > 1 || v[2] >= EMS_PORT_NB || v[3] >= EMS_ADDR_NB || v[6] > 1 || v[7] > 1) return ST_CFG_BAD;
    // The network card : values of the PicoMEM setup menu, or not changed
    if (v[4] != now.net_port && v[4] && (v[4] < 0x300 || v[4] > 0x380 || v[4] % 32)) return ST_CFG_BAD;
    if (v[5] != now.net_irq && v[5] != 3 && v[5] != 5 && v[5] != 7) return ST_CFG_BAD;
    if (v[8] != now.cd_port && v[8] && v[8] != 0x250 && v[8] != 0x260 && v[8] != 0x270) return ST_CFG_BAD;
    s->cd_port = (uint16_t)v[8];
    s->pmram = (uint8_t)v[0]; s->psram = (uint8_t)v[1]; s->ems_port = (uint8_t)v[2]; s->ems_addr = (uint8_t)v[3];
    s->net_port = (uint16_t)v[4]; s->net_irq = (uint8_t)v[5]; s->fast = (uint8_t)v[6]; s->rtc = (uint8_t)v[7];

    if ((s->psram || s->ems_port) && !psram_ok()) return ST_CFG_PSRAM;
    if (s->ems_port)                                 // 64 KB not used by the PC
        for (int i = 0; i < 4; i++) {
            uint8_t m = PM_Config->MEM_Map[(s->ems_addr ? 56 : 52) + i];
            if (m != MEM_NULL && m != MEM_RAM && m != MEM_PSRAM && m != MEM_EMS) return ST_CFG_EMS;
        }

    // Each new port must be free. The other settings are not checked, to not refuse a change for something else
    pm_setcfg_t o = *s;
    if (s->ems_port && s->ems_port != now.ems_port) {
        o.ems_port = 0;
        uint16_t p = (uint16_t)(EMS_Port_List[s->ems_port] << 3);
        if (!pm_setcfg_port_free(&o, p, 8) || !pm_soundcfg_port_free(p, 8)) return ST_CFG_PORT;
        o.ems_port = s->ems_port;
    }
    if (s->net_port && s->net_port != now.net_port) {
        o.net_port = 0;
        if (!pm_setcfg_port_free(&o, s->net_port, 32) || !pm_soundcfg_port_free(s->net_port, 32)) return ST_CFG_PORT;
        o.net_port = s->net_port;
    }
    if (s->cd_port && s->cd_port != now.cd_port) {
        o.cd_port = 0;
        if (!pm_setcfg_port_free(&o, s->cd_port, 8) || !pm_soundcfg_port_free(s->cd_port, 8)) return ST_CFG_PORT;
        o.cd_port = s->cd_port;
    }
    if (s->rtc && !now.rtc) {
        o.rtc = 0;
        if (!pm_setcfg_port_free(&o, 0x2C0, 32) || !pm_soundcfg_port_free(0x2C0, 32)) return ST_CFG_PORT;
    }
    return ST_CFG_OK;
}

pm_setcfg_res_t pm_setcfg_set(const char *text)
{
    static pm_setcfg_t s;
    pm_setcfg_res_t res = check(text, &s);
    if (res != ST_CFG_OK) return res;
    const pm_cfg_part_t part[] = {
        { offsetof(PMCFG_t, PMRAM_Ext),  &s.pmram,    1 },
        { offsetof(PMCFG_t, PSRAM_Ext),  &s.psram,    1 },
        { offsetof(PMCFG_t, EMS_Port),   &s.ems_port, 1 },
        { offsetof(PMCFG_t, EMS_Addr),   &s.ems_addr, 1 },
        { offsetof(PMCFG_t, ne2000Port), &s.net_port, 2 },
        { offsetof(PMCFG_t, ne2000IRQ),  &s.net_irq,  1 },
        { offsetof(PMCFG_t, FastBoot),   &s.fast,     1 },
        { offsetof(PMCFG_t, UseRTC),     &s.rtc,      1 },
        { offsetof(PMCFG_t, MKE_Port),   &s.cd_port,  2 } };
    bool ok = PM_EnableSD() && pm_SaveConfigParts(part, sizeof part / sizeof part[0]);
    PM_PICO_EnablePSRAM();
    if (!ok) return ST_CFG_SD;
    pm_setcfg_t now;
    live(&now);
    next_cfg = s;
    pending = s.pmram != now.pmram || s.psram != now.psram || s.ems_port != now.ems_port || s.ems_addr != now.ems_addr ||
              s.net_port != now.net_port || s.net_irq != now.net_irq || s.fast != now.fast || s.rtc != now.rtc || s.cd_port != now.cd_port;
    return ST_CFG_OK;
}

void pm_setcfg_boot(void)
{
    if (!pending) return;
    pending = false;
    PM_Config->PMRAM_Ext = next_cfg.pmram;     PM_Config->PSRAM_Ext = next_cfg.psram;
    PM_Config->EMS_Port = next_cfg.ems_port;   PM_Config->EMS_Addr = next_cfg.ems_addr;
    PM_Config->ne2000Port = next_cfg.net_port; PM_Config->ne2000IRQ = next_cfg.net_irq;
    PM_Config->FastBoot = next_cfg.fast;       PM_Config->UseRTC = next_cfg.rtc;
    PM_Config->MKE_Port = next_cfg.cd_port;
    PM_INFO("[CFG] Settings of the web page applied\n");
}
