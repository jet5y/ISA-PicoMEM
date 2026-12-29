/* PicoMEM web page : Content of a new hard disk image.
 * One partition of the size of the disk, FAT16, like FDISK and FORMAT of DOS 4 to 6.
 */
#include <string.h>
#include "web_blank.h"

#define SPT   63u
#define HEADS 16u                       // Up to 1024 cylinders, more heads after that
#define ROOT  32u                       // Sectors : 512 entries

static void w16(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void w32(uint8_t *p, uint32_t v) { w16(p, v); w16(p + 2, v >> 16); }

void web_blank_init(web_blank_t *b, uint32_t mb, uint32_t serial)
{
    // More than 1024 cylinders : 32, 64... heads, the same as imageDisk::Set_Geometry finds with the size of the file
    uint32_t cyls = mb * 2048u / (SPT * HEADS), shift, old;
    do {
        old = cyls;
        shift = cyls > 8192 ? 4 : cyls > 4096 ? 3 : cyls > 2048 ? 2 : cyls > 1024 ? 1 : 0;
        cyls = (cyls >> shift) << shift;
    } while (cyls != old);
    b->total = cyls * SPT * HEADS;
    b->cyls = (uint16_t)(cyls >> shift);
    b->heads = (uint16_t)(HEADS << shift);
    b->serial = serial;
    uint32_t part = b->total - SPT;
    b->spc = part <= 262144u ? 4 : part <= 524288u ? 8 : part <= 1048576u ? 16 : part <= 2097152u ? 32 : 64;
    uint32_t spf = 1;
    for (;;) {                          // The FAT must describe all the clusters
        uint32_t clusters = (part - 1 - 2 * spf - ROOT) / b->spc, need = ((clusters + 2) * 2 + 511) / 512;
        if (need <= spf) break;
        spf = need;
    }
    b->spf = (uint16_t)spf;
    b->meta = SPT + 1 + 2 * spf + ROOT;
}

void web_blank_sector(const web_blank_t *b, uint32_t n, uint8_t *s)
{
    // Boot sector : Print the text, wait for a key, then start again
    static const uint8_t code[] = { 0x31,0xC0,0x8E,0xD8,0xBE,0x5A,0x7C,0xFC,0xAC,0x08,0xC0,0x74,0x09,0xB4,0x0E,0xBB,7,0,
                                    0xCD,0x10,0xEB,0xF2,0x30,0xE4,0xCD,0x16,0xCD,0x19 };
    static const char text[] = "This disk has no DOS yet. Press a key\r\n";
    const uint32_t part = b->total - SPT;
    memset(s, 0, 512);
    if (n == 0) {
        memcpy(s, pm_new_mbr(), 446);
        uint8_t *p = s + 446;
        const uint32_t c = b->cyls - 1u;
        p[0] = 0x80;                    // Active
        p[1] = 1; p[2] = 1; p[3] = 0;   // Head, sector, cylinder
        p[4] = part < 65536u ? 4 : 6;
        p[5] = (uint8_t)(b->heads - 1); p[6] = (uint8_t)(SPT | ((c >> 2) & 0xC0)); p[7] = (uint8_t)c;
        w32(p + 8, SPT);
        w32(p + 12, part);
        w16(s + 510, 0xAA55);
        return;
    }
    if (n < SPT) return;
    n -= SPT;
    if (n == 0) {
        memcpy(s, "\xEB\x3C\x90MSDOS5.0", 11);
        w16(s + 11, 512); s[13] = b->spc; w16(s + 14, 1); s[16] = 2; w16(s + 17, ROOT * 16);
        if (part < 65536u) w16(s + 19, part); else w32(s + 32, part);
        s[21] = 0xF8; w16(s + 22, b->spf); w16(s + 24, SPT); w16(s + 26, b->heads); w32(s + 28, SPT);
        s[36] = 0x80; s[38] = 0x29; w32(s + 39, b->serial);
        memcpy(s + 43, "NO NAME    FAT16   ", 19);
        memcpy(s + 62, code, sizeof code);
        memcpy(s + 62 + sizeof code, text, sizeof text);
        w16(s + 510, 0xAA55);
        return;
    }
    if (n == 1 || n == 1u + b->spf) w32(s, 0xFFFFFFF8u);
}
