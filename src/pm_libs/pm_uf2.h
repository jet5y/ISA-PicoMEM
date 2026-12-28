// Check of a PicoMEM 2 firmware file (.uf2), one 512 bytes block after the other
#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <string.h>

#define UF2_XIP      0x10000000u
#define UF2_MAX_IMG  0x800000u         // Half of the flash : the other half receives the new firmware
#define UF2_FAM_ARM  0xE48BFF59u       // RP2350 ARM secure
#define UF2_FAM_ABS  0xE48BFF57u       // Added by the SDK for a chip bug, not a part of the firmware

typedef struct {
    uint32_t next, total, crc, sp, entry;
    uint8_t  match;
    bool     bad, found;
} pm_uf2_t;

static inline uint32_t uf2_u32(const uint8_t *p) { return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }

static inline uint32_t uf2_crc(uint32_t crc, const uint8_t *p, uint32_t n)
{
    static const uint32_t t[16] = {
        0x00000000, 0x1DB71064, 0x3B6E20C8, 0x26D930AC, 0x76DC4190, 0x6B6B51F4, 0x4DB26158, 0x5005713C,
        0xEDB88320, 0xF00F9344, 0xD6D6A3E8, 0xCB61B38C, 0x9B64C2B0, 0x86D3D2D4, 0xA00AE278, 0xBDBDF21C };
    crc = ~crc;
    while (n--) { crc ^= *p++; crc = crc >> 4 ^ t[crc & 15]; crc = crc >> 4 ^ t[crc & 15]; }
    return ~crc;
}

static inline void pm_uf2_start(pm_uf2_t *u) { memset(u, 0, sizeof *u); }

// Return the 256 bytes to write at (u->next - 1) * 256. NULL : Nothing to write, or not valid (u->bad)
static inline const uint8_t *pm_uf2_block(pm_uf2_t *u, const uint8_t *b)
{
    static const char name[] = "PMBIOSPicoMEM 2";      // In the BIOS of all the PicoMEM 2 firmwares
    if (u->bad) return NULL;
    uint32_t flags = uf2_u32(b + 8), addr = uf2_u32(b + 12), size = uf2_u32(b + 16),
             no = uf2_u32(b + 20), total = uf2_u32(b + 24), family = uf2_u32(b + 28);
    u->bad = true;
    if (uf2_u32(b) != 0x0A324655 || uf2_u32(b + 4) != 0x9E5D5157 || uf2_u32(b + 508) != 0x0AB16F30) return NULL;
    if (size != 256 || !(flags & 0x2000)) return NULL;
    if (family == UF2_FAM_ABS && u->next == 0 && addr >= UF2_XIP + UF2_MAX_IMG) { u->bad = false; return NULL; }
    if (family != UF2_FAM_ARM || (flags & 1) || no != u->next || addr != UF2_XIP + no * 256) return NULL;
    if (no == 0) {
        if (total < 16 || total > UF2_MAX_IMG / 256) return NULL;
        u->total = total;
        u->sp = uf2_u32(b + 32);
        u->entry = uf2_u32(b + 36);
    }
    if (total != u->total || no >= total) return NULL;
    const uint8_t *d = b + 32;
    for (int i = 0; i < 256 && !u->found; i++) {
        if (d[i] == (uint8_t)name[u->match]) u->match++;
          else u->match = u->match == 7 && d[i] == 'M' ? 2 : d[i] == 'P';
        if (!name[u->match]) u->found = true;
    }
    u->crc = uf2_crc(u->crc, d, 256);
    u->next++;
    u->bad = false;
    return d;
}

static inline bool pm_uf2_ok(const pm_uf2_t *u)        // At the end of the file
{
    return !u->bad && u->total && u->next == u->total && u->found
        && u->sp > 0x20000000u && u->sp <= 0x20082000u
        && (u->entry & 1) && u->entry > UF2_XIP && u->entry < UF2_XIP + u->total * 256;
}
