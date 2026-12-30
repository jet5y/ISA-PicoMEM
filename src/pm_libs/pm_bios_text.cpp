/* The fixed text of the BIOS setup menu, see pm_bios_text.h */
#include <stdint.h>
#include <string.h>
#include "pico/stdlib.h"
#include "../pm_debug.h"
#include "../pm_gvars.h"
#include "../pm_defines.h"
#include "pm_pccmd.h"
#include "pm_update.h"
#include "dev_memory.h"
#include "pm_bios_text.h"

#define G_B   0x17      // Same names as in bios_menu.asm : grey on blue
#define BL_LB 0x30
#define W_LB  0x3F
#define BK_G  0x70
#define BL_G  0x71
#define R_G   0x74

#if BOARD_PM15 || BOARD_PM20
#define PM2 1
#else
#define PM2 0
#endif

typedef struct { uint8_t x, y, attr; const char *text; } text_t;
typedef struct { uint8_t x, y, rows, width; } bracket_t;      // "[   ]", width without the brackets

static const text_t titles[] = {
    { 3, 1, 0, "Main " }, { 11, 1, 0, "Memory " }, { 21, 1, 0, "Disk " }, { 29, 1, 0, "Audio " }, { 38, 1, 0, "Other " }, { 46, 1, 0, "Tools " } };

static const text_t main_t[] = {
    { 1, 0, BL_LB, PM_FW_NAME },
#if PM2
    { 28, 0, BL_LB, "PicoMEM 2 Setup Utility" },
#else
    { 30, 0, BL_LB, "PicoMEM Setup Utility" },
#endif
    { 61, 0, BL_LB, "By jet5y & FreddyV" },
    { 2, 23, W_LB, "Esc" }, { 14, 23, W_LB, "\x19\x18" }, { 32, 23, W_LB, "Enter" }, { 14, 24, W_LB, "\x1B\x1A" },
    { 7, 23, BL_LB, "Exit" }, { 18, 23, BL_LB, "Select Item" }, { 38, 23, BL_LB, "Change Value" }, { 18, 24, BL_LB, "Select Menu" } };

static const text_t page0[] = {
    { 3, 6, BL_G, "System Memory:" }, { 22, 6, BL_G, "- Floppy Drives:" }, { 41, 6, BL_G, "- Hard Disks:" }, { 3, 7, BL_G, "PicoMEM IRQ:" },
    { 3, 9, BK_G, "- PicoMEM Base Settings -" },
    { 3, 11, BL_G, "Fast Boot: " },
    { 3, 20, BL_G, "JetMEM:           https://github.com/jet5y/ISA-PicoMEM" },
    { 3, 21, BL_G, "Original PicoMEM: https://github.com/FreddyVRetro/ISA-PicoMEM" } };
static const bracket_t br0[] = { { 15, 11, 1, 3 } };

static const text_t page1[] = {
    { 3, 9, BL_G, "Quick setup:" }, { 3, 11, BL_G, "Fast RAM, up to     KB" }, { 3, 12, BL_G, "Slower RAM (PSRAM)" }, { 3, 13, BL_G, "Skip video area A000-BFFF" },
    { 3, 14, BL_G, "Allow more than 640 KB" }, { 3, 15, BL_G, "EMS port" }, { 3, 16, BL_G, "EMS address" }, { 3, 17, BL_G, "8 KB after the BIOS" },
    { 3, 18, BK_G, "In DOS, upper memory needs PMUMB.SYS and EMS needs PMEMM.EXE" },
    { 3, 20, BK_G, "Map, 16 KB each:  PC      S:System RAM  V:Video     R:ROM  -:Free" },
    { 21, 21, BK_G, "PicoMEM M:Fast RAM    P:Slower RAM  E:EMS  B:BIOS" } };
static const bracket_t br1[] = { { 30, 9, 1, 18 }, { 30, 11, 4, 3 }, { 30, 15, 2, 4 }, { 30, 17, 1, 3 } };
#define MAP_Y 3
static const text_t map_t[] = {                               // After the frame of the memory map. The spaces are not drawn
    { 47, MAP_Y, BK_G, "\xC2" }, { 47, MAP_Y + 1, BK_G, "\xB3" }, { 47, MAP_Y + 2, BK_G, "\xB3" }, { 47, MAP_Y + 3, BK_G, "\xC1" },
    { 23, MAP_Y, BL_G, "Conventional" }, { 50, MAP_Y, BL_G, "Video" }, { 60, MAP_Y, BL_G, "ROM/EMS" } };

static const text_t page2[] = {
    { 3, 4, BL_G, "Floppy Drive A:" }, { 3, 5, BL_G, "Floppy Drive B:" },
    { 3, 7, BL_G, "HD Drive 0:" }, { 3, 8, BL_G, "HD Drive 1:" }, { 3, 9, BL_G, "HD Drive 2:" }, { 3, 10, BL_G, "HD Drive 3:" },
#if PM2
    { 3, 12, BL_G, "CD-ROM:" }, { 3, 13, BL_G, "MKE CD Port:" },
#endif
    { 3, 15, BL_G, "PicoMEM Boot Code:" }, { 3, 16, BL_G, "New Disk Image:" }, { 20, 16, BK_G, "Select" }, { 30, 15, BK_G, "- Set Off for XTIDE/Disk BIOS" },
#if PM2
    { 3, 20, BK_G, "Floppy, Disk and CD-ROM Images : Under FLOPPY, HDD and CDROM Folders" },
#else
    { 3, 20, BK_G, "Floppy and Disk Images : Under FLOPPY and HDD Folders" },
#endif
    { 3, 21, BK_G, "Image names: 48 characters maximum. Long names are shown shorter here" } };
static const bracket_t br2[] = { { 20, 4, 2, 20 }, { 20, 7, 4, 20 },
#if PM2
    { 20, 12, 1, 20 }, { 20, 13, 1, 3 },
#endif
    { 23, 15, 1, 3 } };

static const text_t page3[] = {
    { 2, 4, BK_G, "All Sound Cards" }, { 3, 6, BL_G, "At start:" }, { 2, 8, BK_G, "Sound Cards" },
    { 3, 10, BL_G, "Adlib:" }, { 3, 11, BL_G, "CMS  :" }, { 3, 12, BL_G, "Tandy:" }, { 3, 13, BL_G, "Mindscape:" },
#if PM2
    { 3, 20, BL_G, "Covox/Sound Blaster/GUS/GM : Use PMINIT" },
#else
    { 3, 20, BL_G, "Covox/Sound Blaster : Use PMINIT" },
#endif
    { 30, 10, BK_G, "- Port 388h" }, { 30, 13, BK_G, "- May conflict with XTIDE and NE2000" } };
static const bracket_t br3[] = { { 14, 6, 1, 4 }, { 14, 10, 4, 3 } };

static const text_t page4[] = {
    { 2, 4, BK_G, "Wifi: " }, { 2, 6, BK_G, "NE2000 (network)" }, { 3, 7, BL_G, "Port :" }, { 3, 8, BL_G, "IRQ  :" },
    { 2, 10, BK_G, "Other" }, { 3, 11, BL_G, "USB Host :" }, { 3, 12, BL_G, "USB Joystick  :" }, { 3, 13, BL_G, "MM58167AN RTC :" },
#if PM2
    { 3, 14, BL_G, "Bluetooth     :" }, { 40, 14, BK_G, "- May freeze at startup. Power off" }, { 42, 15, BK_G, "and on after a change" },
#endif
    { 40, 7, BK_G, "- XTIDE Default port is 300h" }, { 40, 12, BK_G, "- PC Joystick is on Port 201h" }, { 40, 13, BK_G, "- Port 2C0, SixPakPlus V1" } };
static const bracket_t br4[] = { { 11, 7, 1, 4 }, { 11, 8, 1, 3 }, { 15, 11, 1, 3 }, { 20, 12, PM2 ? 3 : 2, 3 } };

static const text_t page5[] = {
    { 2, 4, BK_G, "PicoMEM Infos" }, { 2, 5, BK_G, "Devices Infos" }, { 2, 6, BK_G, "ROM/RAM Dump" }, { 2, 7, BK_G, "Memory Speed" } };

static const text_t no_psram[] = { { 3, 19, R_G, "PSRAM not working: No slower RAM and no EMS" } };
static const text_t no_ems[]   = { { 3, 19, R_G, "EMS not possible: Segments D000 and E000 are both in use" } };
static const text_t no_sd[]    = { { 20, 18, R_G, "Warning: SD not present or error" } };

static const text_t save[] = {
    { 23, 10, BK_G, "Save the configuration?" },
    { 23, 12, BL_G, "Y" },   { 28, 12, BK_G, "Yes, save it" },
    { 23, 13, BL_G, "N" },   { 28, 13, BK_G, "No, undo the changes" },
    { 23, 14, BL_G, "Esc" }, { 28, 14, BK_G, "Go back to the setup" } };

#define N(a) (sizeof(a) / sizeof((a)[0]))
static const struct { const text_t *t; uint8_t nt; const bracket_t *b; uint8_t nb; } blocks[] = {
    { page0, N(page0), br0, N(br0) }, { page1, N(page1), br1, N(br1) }, { page2, N(page2), br2, N(br2) }, { page3, N(page3), br3, N(br3) },
    { page4, N(page4), br4, N(br4) }, { page5, N(page5), nullptr, 0 },
    { main_t, N(main_t), nullptr, 0 }, { no_psram, N(no_psram), nullptr, 0 }, { no_ems, N(no_ems), nullptr, 0 }, { no_sd, N(no_sd), nullptr, 0 },
    { save, N(save), nullptr, 0 } };

static int now;                                               // Attribute already sent, -1 : unknown

static void put(uint8_t x, uint8_t y, uint8_t attr, const char *text)
{
    if (attr != now) PC_SetTextAttr(attr);
    now = attr;
    PC_Setpos(x, y);
    PC_printf("%s", text);
}

static void put_all(const text_t *t, unsigned n)
{
    for (; n--; t++) put(t->x, t->y, t->attr, t->text);
}

static void memory_map(void)
{
    char s[3] = "0x";
    PC_SetTextAttr(BK_G);
    now = BK_G;
    PC_PrintRectangle(6, MAP_Y, 65, 2);
    for (int i = 0; i < 16; i++) {                            // One number for 4 blocks of 16 KB
        s[0] = '0'; s[1] = "0123456789ABCDEF"[i];
        put((uint8_t)(8 + i * 4 + (i >= 10)), MAP_Y + 1, BK_G, s);
    }
    put_all(map_t, N(map_t));
}

static uint8_t cfg_before[sizeof(PMCFG_t)];                   // Configuration when the setup started
static bool    cfg_kept;

void pm_bios_draw(uint8_t block)
{
    now = -1;
    if (block == BT_MAIN) { memcpy(cfg_before, PM_Config, sizeof cfg_before); cfg_kept = true; }
    if (block == BT_UNDO) {
        if (cfg_kept) memcpy(PM_Config, cfg_before, sizeof cfg_before);
        return;
    }
    if (block == BT_SAVE) {
        PC_SetTextAttr(BK_G);
        PC_PrintRectangle(20, 8, 34, 7);
    }
    if (block >= BT_TITLE) {
        const unsigned i = block - BT_TITLE;
        if (i < N(titles)) put(titles[i].x, titles[i].y, G_B, titles[i].text);
        return;
    }
    if (block >= N(blocks)) return;
    if (block < N(titles)) put(titles[block].x, titles[block].y, BL_G, titles[block].text);
    if (block == BT_MAIN) for (unsigned i = 0; i < N(titles); i++) put(titles[i].x, titles[i].y, G_B, titles[i].text);
    put_all(blocks[block].t, blocks[block].nt);
    for (unsigned i = 0; i < blocks[block].nb; i++) {
        const bracket_t *b = &blocks[block].b[i];
        char s[24];
        memset(s, ' ', sizeof s);
        s[0] = '['; s[b->width + 1] = ']'; s[b->width + 2] = 0;
        for (uint8_t r = 0; r < b->rows; r++) put(b->x, b->y + r, BK_G, s);
    }
    if (block == 1) {
        memory_map();
        const uint16_t seg = PM_BIOSADDRESS + 0x600;          // Same rules as dev_memory_fill_bios_hole
        const bool can = !(PM_BIOSADDRESS & 0x3FF) && seg < 0xF000;
        const bool rom = can && PC_MR16((uint32_t)seg << 4) == 0xAA55;
        PC_SetTextAttr(BK_G);
        PC_Setpos(36, 17);
        if (can && !rom) PC_printf("- Upper memory at %04X-%04X", seg, seg + 0x1FF);
          else PC_printf(rom ? "- NOT POSSIBLE: another card is at %04X" : "- Not possible with the BIOS at %04X", rom ? seg : PM_BIOSADDRESS);
    }
}

/* Tools page : speed of the memories, measured by copying from them to the PC RAM (REP MOVSW).
 * In the setup, before DOS : 1000:0 to 4000:0 is free. Nothing else is written, except the second text page of the screen */
static uint32_t copy_us(uint32_t from, uint32_t to, uint16_t size)
{
    const uint32_t t = time_us_32();
    for (int i = 0; i < 4; i++) PC_MemCopy(from, to, size);
    return time_us_32() - t;
}

static uint32_t speed(uint32_t from, uint32_t to, uint16_t size)      // KB/s
{
    const uint32_t cmd = copy_us(0x10000, 0x12000, 2);      // Time of the commands alone : 10 % of a 4 KB copy on a 486
    uint32_t us = copy_us(from, to, size);
    us = us > 2 * cmd ? us - cmd : us;
    return us ? (uint32_t)(4000000ull * size / 1024 / us) : 0;
}

static void show_speed(uint8_t y, const char *what, uint32_t kb)
{
    PC_Setpos(18, y);
    if (kb) PC_printf("%-34s %3lu.%02lu MB/s", what, (unsigned long)(kb / 1024), (unsigned long)(kb % 1024 * 100 / 1024));
      else  PC_printf("%-34s      ---", what);
}

void pm_app_memspeed(uint32_t card, uint16_t pc_kb)
{
    PC_SetTextAttr(BL_G);
    PC_Setpos(18, 4);
    PC_printf("Memory speed");
    PC_SetTextAttr(BK_G);
    if (pc_kb < 256) { PC_Setpos(18, 6); PC_printf("This test needs 256 KB of RAM in the PC"); return; }
    const bool mono = (PC_MR16(0x449) & 0xFF) == 7;
    const uint32_t screen = mono ? 0xB0000 : 0xB8000;
    show_speed(6, "PC memory, 4 KB block",  speed(0x10000, 0x12000, 4096));
    show_speed(7, "PC memory, 64 KB block",          speed(0x10000, 0x20000, 0xFFF0));
    show_speed(8, "PC BIOS, reading",                speed(0xF0000, 0x20000, 0xFFF0));
    show_speed(9, "Screen memory, reading",          speed(screen, 0x20000, 4000));
    show_speed(10, "Screen memory, writing",         mono ? 0 : speed(0x20000, screen + 4096, 4000));
    show_speed(11, "PicoMEM memory, reading",        speed(card, 0x20000, 0x4000));
    PC_Setpos(18, 13);
    PC_printf("Measured by copying. Every copy also writes to a memory,");
    PC_Setpos(18, 14);
    PC_printf("so the cache of the PC makes only a small difference.");
}
