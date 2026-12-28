// New hard disk image : partitioned and formatted (FAT16), empty
#pragma once
#include <stdint.h>
#include <stdbool.h>
#ifdef __cplusplus
extern "C" {
#endif
#define WEB_BLANK_MIN 17u               // MB. Smaller : FAT12 for DOS
#define WEB_BLANK_MAX 504u              // 1024 cylinders, the limit of the BIOS and of DOS
typedef struct {
    uint32_t total;                     // Sectors of the image, whole cylinders (16 heads, 63 sectors)
    uint32_t meta;                      // Sectors to write at the start, the others are free space
    uint32_t serial;
    uint16_t cyls, spf;
    uint8_t  spc;
} web_blank_t;
void web_blank_init(web_blank_t *b, uint32_t mb, uint32_t serial);
void web_blank_sector(const web_blank_t *b, uint32_t n, uint8_t *buf);     // 512 bytes
extern const uint8_t *pm_new_mbr(void); // pm_disk.cpp : Code and empty partition table
#ifdef __cplusplus
}
#endif
