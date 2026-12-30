/* Snapshot of a hard disk image, see pm_undo.h */
#include "pm_undo.h"
#include <string.h>
#include <stddef.h>

#define IDX_FILE   "0:/" UNDO_IDX_NAME
#define DAT_FILE   "0:/" UNDO_DAT_NAME
#define BLOCK      32768u
#define BUF        8192u
#define MAX_BLOCKS 65536u                    // 2 GB
#define PER_SECT   64u                       // Index entries in a sector
#define GROW       (4u * 1024 * 1024)        // Space reserved at once in UNDO_DAT

typedef struct {                             // First sector of UNDO_IDX
    char magic[8];
    uint32_t state, reason, gen, clust, size, stamp, time;   // stamp 0 : not known, the image is being closed
    char path[100];
    uint32_t crc;                            // Of the fields before
} head_t;

typedef struct { uint16_t block, gen; uint32_t crc; } entry_t;   // gen : an entry of another generation is free

_Static_assert(sizeof(head_t) <= 512 && sizeof(entry_t) == 8, "size");

static union { head_t h; uint8_t raw[512]; } hd;
static entry_t sect[PER_SECT];               // Index sector of the next entry
static uint8_t saved[MAX_BLOCKS / 8];        // Blocks already in UNDO_DAT
static uint8_t buf[BUF] __attribute__((aligned(4)));
static FIL idx, dat;
static bool opened;                          // idx and dat are open and hd is valid
static bool looked;                          // The files were searched since the start of the card
static bool trusted;                         // Attached since the start of the card : nobody else can have changed the image
static FIL *image;                           // Mounted image, NULL : not used by the PC
static uint32_t count, work;                 // Entries, entries checked or written
static uint32_t cached;                      // Index sector kept by get_entry, + 1. 0 at the start of a pass
static bool checking, rolling;
static uint8_t retries, wrong;               // Of this block
static bool bad;                             // A wrong block was written
static bool late;                            // The header is not written yet

static uint32_t crc32(uint32_t c, const uint8_t *p, uint32_t n)
{
    static const uint32_t t[16] = {
        0x00000000, 0x1DB71064, 0x3B6E20C8, 0x26D930AC, 0x76DC4190, 0x6B6B51F4, 0x4DB26158, 0x5005713C,
        0xEDB88320, 0xF00F9344, 0xD6D6A3E8, 0xCB61B38C, 0x9B64C2B0, 0x86D3D2D4, 0xA00AE278, 0xBDBDF21C };
    c = ~c;
    while (n--) { c ^= *p++; c = c >> 4 ^ t[c & 15]; c = c >> 4 ^ t[c & 15]; }
    return ~c;
}

// After an error, FatFs refuses any access, and the cluster of the file may not be the one of its position : from the start
static FRESULT failed(FIL *f, FRESULT fr) { f->err = 0; f_lseek(f, 0); return fr; }

static FRESULT rd(FIL *f, uint32_t pos, void *b, uint32_t n)
{
    UINT got = 0;
    FRESULT fr = f_tell(f) == pos ? FR_OK : f_lseek(f, pos);
    if (fr == FR_OK) fr = f_read(f, b, n, &got);
    return fr != FR_OK ? failed(f, fr) : got != n ? FR_INT_ERR : fr;
}

// Whole sectors only : FatFs writes them at once
static FRESULT wr(FIL *f, uint32_t pos, const void *b, uint32_t n)
{
    UINT done = 0;
    FRESULT fr = f_tell(f) == pos ? FR_OK : f_lseek(f, pos);
    if (fr == FR_OK) fr = f_write(f, b, n, &done);
    return fr != FR_OK ? failed(f, fr) : done != n ? FR_DENIED : fr;
}

static FRESULT put_head(void)
{
    hd.h.crc = crc32(0, hd.raw, offsetof(head_t, crc));
    const FRESULT fr = wr(&idx, 0, hd.raw, 512);
    late = fr != FR_OK;
    return fr;
}

static void lose(undo_reason_t why)
{
    checking = rolling = false;
    hd.h.state = UNDO_LOST;
    hd.h.reason = why;
    put_head();                              // If it fails : again at the next write of the PC
}

static uint32_t blocks_of(uint32_t size) { return (size + BLOCK - 1) / BLOCK; }
static uint32_t block_len(uint32_t b) { uint32_t left = hd.h.size - b * BLOCK; return left < BLOCK ? left : BLOCK; }

static void close_all(void)
{
    if (opened) { f_close(&idx); f_close(&dat); }
    opened = checking = rolling = late = false;
    image = NULL;
    count = work = 0;
}

// Read the index, once after the start of the card
static void look(void)
{
    if (looked) return;
    looked = true;
    FRESULT fr = f_open(&idx, IDX_FILE, FA_READ | FA_WRITE);
    if (fr != FR_OK) { if (fr != FR_NO_FILE) looked = false; return; }
    fr = rd(&idx, 0, hd.raw, 512);
    if (fr != FR_OK || memcmp(hd.h.magic, "PMUNDO1", 8) || hd.h.crc != crc32(0, hd.raw, offsetof(head_t, crc)) || !hd.h.size ||
        hd.h.state < UNDO_ACTIVE || hd.h.state > UNDO_LOST) {
        f_close(&idx);
        if (fr != FR_OK) looked = false;     // Try again
        return;
    }
    if (f_open(&dat, DAT_FILE, FA_READ | FA_WRITE) != FR_OK) { f_close(&idx); return; }
    opened = true;
    memset(saved, 0, sizeof saved);
    count = 0;
    const uint32_t max = blocks_of(hd.h.size);
    bool end = hd.h.state == UNDO_LOST;
    while (!end && count < max) {
        uint32_t n = (max - count + PER_SECT - 1) / PER_SECT * 512;
        if (n > BUF) n = BUF;
        if (rd(&idx, 512 + count * 8, buf, n) != FR_OK) { lose(UR_ERROR); return; }
        const entry_t *e = (const entry_t *)buf;
        for (uint32_t i = 0; i < n / 8 && count < max; i++) {
            if (i % PER_SECT == 0) memcpy(sect, e + i, 512);
            if (e[i].gen != (uint16_t)hd.h.gen) { end = true; break; }
            if (e[i].block >= max || (saved[e[i].block / 8] >> (e[i].block % 8) & 1)) { lose(UR_DAMAGED); return; }
            saved[e[i].block / 8] |= (uint8_t)(1u << (e[i].block % 8));
            count++;
        }
    }
    if (f_size(&dat) < (FSIZE_t)count * BLOCK) lose(UR_DAMAGED);
}

static bool usable(void) { return opened && hd.h.state != UNDO_LOST; }

void pm_undo_detach(void)
{
    checking = rolling = false;
    if (image && usable()) { hd.h.stamp = 0; put_head(); }   // Closing the image changes its date
    image = NULL;
}

void pm_undo_attach(FIL *img, const char *path, uint32_t stamp)
{
    look();
    if (!usable() || image || img->obj.fs != idx.obj.fs || img->obj.sclust != hd.h.clust || f_size(img) != hd.h.size) return;
    if (!trusted && hd.h.stamp && hd.h.stamp != stamp) { lose(UR_OUTSIDE); return; }
    trusted = true;
    if (hd.h.stamp != stamp || strncmp(hd.h.path, path, sizeof hd.h.path - 1)) {
        hd.h.stamp = stamp;
        strncpy(hd.h.path, path, sizeof hd.h.path - 1);
        if (put_head() != FR_OK) { lose(UR_ERROR); return; }
    }
    image = img;
}

static uint32_t stamp_of(const char *path)
{
    static FILINFO fi;                       // Too big for the stack
    return f_stat(path, &fi) == FR_OK ? (uint32_t)fi.fdate << 16 | fi.ftime : 0;
}

bool pm_undo_mounted(void)
{
    look();
    if (!usable()) return false;
    if (!image) {                            // The PC uses another disk now : from here, the image must not change
        if (!hd.h.stamp && (hd.h.stamp = stamp_of(hd.h.path)) != 0) put_head();
        trusted = false;
        return false;
    }
    if (hd.h.state != UNDO_ARMED && hd.h.state != UNDO_ROLLING) return false;
    hd.h.state = UNDO_ROLLING;
    hd.h.stamp = 0;                          // The end changes the date of the image
    if (put_head() != FR_OK) { hd.h.state = UNDO_ARMED; return false; }
    work = 0;
    retries = wrong = 0;
    cached = 0;
    bad = false;
    rolling = true;
    return true;
}

static FRESULT get_entry(uint32_t i, entry_t *e)
{
    if (i / PER_SECT == count / PER_SECT) { *e = sect[i % PER_SECT]; return FR_OK; }
    static entry_t s[PER_SECT];              // A full sector : it does not change during a pass
    if (cached != i / PER_SECT + 1) {
        cached = 0;
        FRESULT fr = rd(&idx, 512 + i / PER_SECT * 512, s, 512);
        if (fr != FR_OK) return fr;
        cached = i / PER_SECT + 1;
    }
    *e = s[i % PER_SECT];
    return FR_OK;
}

// Read an old block, and write it to the image
static FRESULT one_block(uint32_t i, bool write, bool *ok)
{
    entry_t e;
    FRESULT fr = get_entry(i, &e);
    if (fr != FR_OK) return fr;
    const uint32_t len = block_len(e.block);
    uint32_t crc = 0;
    if (write) web_backup_write(image, e.block * BLOCK);
    for (uint32_t p = 0; p < len; p += BUF) {
        const uint32_t n = len - p < BUF ? len - p : BUF;
        fr = rd(&dat, i * BLOCK + p, buf, n);
        if (fr != FR_OK) return fr;
        crc = crc32(crc, buf, n);
        if (write && (fr = wr(image, e.block * BLOCK + p, buf, n)) != FR_OK) return fr;
    }
    *ok = crc == e.crc;
    return FR_OK;
}

static void rolled(void)
{
    FRESULT fr = f_sync(image);
    if (fr != FR_OK) { hd.h.state = UNDO_ACTIVE; hd.h.reason = UR_RETRY; rolling = false; put_head(); return; }
    hd.h.stamp = stamp_of(hd.h.path);
    if (bad) { lose(UR_DAMAGED); return; }
    // The entries of the old generation are free now : all with one write.
    // Without it the next start would go back again, and lose the new changes : do not let the PC start before
    if (!retries) hd.h.gen = (hd.h.gen & 0xFFFF) % 0xFFFF + 1;
    hd.h.state = UNDO_ACTIVE;
    hd.h.reason = UR_WENT_BACK;
    if (put_head() != FR_OK) { if (++retries >= 100) lose(UR_ERROR); return; }
    rolling = false;
    memset(saved, 0, sizeof saved);
    memset(sect, 0, sizeof sect);
    count = work = 0;
}

bool pm_undo_busy(void) { return checking || rolling; }

bool pm_undo_poll(void)
{
    if (!checking && !rolling) return false;
    bool ok = true;
    if (work < count) {
        if (one_block(work, rolling, &ok) != FR_OK) {
            if (++retries < 10) return true;
            // The old blocks are still there : it is possible to try again
            checking = rolling = false;
            hd.h.state = UNDO_ACTIVE;
            hd.h.reason = UR_RETRY;
            put_head();
            return false;
        }
        if (!ok) {
            if (++wrong < 3) return true;    // Read again
            if (checking) { lose(UR_DAMAGED); return false; }
            bad = true;
        }
        retries = wrong = 0;
        work++;
        return true;
    }
    if (rolling) { rolled(); return rolling; }
    checking = false;
    hd.h.state = UNDO_ARMED;
    hd.h.reason = UR_NONE;
    if (put_head() != FR_OK) { hd.h.state = UNDO_ACTIVE; hd.h.reason = UR_RETRY; }
    return false;
}

void pm_undo_write(FIL *img, uint32_t pos)
{
    if (img != image) return;
    if (late && opened) put_head();
    if (!usable()) return;
    const uint32_t b = pos / BLOCK;
    if (pos >= hd.h.size || (saved[b / 8] >> (b % 8) & 1)) return;
    const uint32_t len = block_len(b), to = count * BLOCK;
    FRESULT fr = FR_OK;
    if (f_size(&dat) < (FSIZE_t)to + BLOCK) {
        // The size is written to the SD before the blocks : the FAT and the folder are not used for the next ones
        FSIZE_t want = (FSIZE_t)to + GROW, all = (FSIZE_t)blocks_of(hd.h.size) * BLOCK;
        if (want > all) want = all;
        fr = f_lseek(&dat, want);
        const bool full = fr == FR_OK && f_size(&dat) < (FSIZE_t)to + BLOCK;
        if (fr == FR_OK) fr = f_sync(&dat);
        if (full) { lose(UR_FULL); return; }
    }
    uint32_t crc = 0;
    for (uint32_t p = 0; fr == FR_OK && p < len; p += BUF) {
        const uint32_t n = len - p < BUF ? len - p : BUF;
        fr = rd(img, b * BLOCK + p, buf, n);
        if (fr == FR_OK) { crc = crc32(crc, buf, n); fr = wr(&dat, to + p, buf, n); }
    }
    if (fr == FR_OK) {
        if (count % PER_SECT == 0) memset(sect, 0, sizeof sect);
        sect[count % PER_SECT] = (entry_t){ (uint16_t)b, (uint16_t)hd.h.gen, crc };
        fr = wr(&idx, 512 + count / PER_SECT * 512, sect, 512);
    }
    if (fr != FR_OK) { lose(UR_ERROR); return; }   // The PC can always write
    saved[b / 8] |= (uint8_t)(1u << (b % 8));
    if (++count % PER_SECT == 0) memset(sect, 0, sizeof sect);
}

static const char *remove_files(void)
{
    close_all();
    FRESULT fr = f_unlink(IDX_FILE);         // First : without index, there is no snapshot
    if (fr == FR_OK || fr == FR_NO_FILE) fr = f_unlink(DAT_FILE);
    memset(&hd, 0, sizeof hd);
    looked = fr == FR_OK || fr == FR_NO_FILE;
    return looked ? NULL : "SD card error";
}

const char *pm_undo_remove(void)
{
    look();
    if (rolling) return "C: is going back to the snapshot, wait for the end";
    if (opened && hd.h.state == UNDO_ROLLING && stamp_of(hd.h.path)) return "This image is only partly back: use it as C: and restart the PC, to finish";
    return remove_files();
}

const char *pm_undo_create(FIL *img, const char *path)
{
    if (!img || !img->obj.fs || !img->obj.sclust || strncmp(path, "0:", 2) || strlen(path) >= sizeof hd.h.path) return "C: is not a disk image of the SD card";
    if (f_size(img) > (FSIZE_t)MAX_BLOCKS * BLOCK - 512 || f_size(img) % 512) return "Only for disks up to 2 GB";
    const char *e = pm_undo_remove();
    if (e) return e;
    FRESULT fr = f_open(&idx, IDX_FILE, FA_READ | FA_WRITE | FA_CREATE_ALWAYS);
    if (fr != FR_OK) return "SD card error";
    fr = f_open(&dat, DAT_FILE, FA_READ | FA_WRITE | FA_CREATE_ALWAYS);
    if (fr != FR_OK) { f_close(&idx); f_unlink(IDX_FILE); return "SD card error"; }
    opened = true;
    // Zeros : no entry, and no valid header until the end
    memset(buf, 0, sizeof buf);
    const uint32_t size = 512 + (blocks_of((uint32_t)f_size(img)) + PER_SECT - 1) / PER_SECT * 512;
    for (uint32_t p = 0; fr == FR_OK && p < size; p += BUF) fr = wr(&idx, p, buf, size - p < BUF ? size - p : BUF);
    if (fr == FR_OK) fr = f_sync(&idx);
    if (fr == FR_OK) {
        memset(&hd, 0, sizeof hd);
        memcpy(hd.h.magic, "PMUNDO1", 8);
        hd.h.state = UNDO_ACTIVE;
        hd.h.gen = 1;
        hd.h.clust = img->obj.sclust;
        hd.h.size = (uint32_t)f_size(img);
        hd.h.stamp = stamp_of(path);
        hd.h.time = get_fattime();
        strcpy(hd.h.path, path);
        fr = put_head();
    }
    if (fr != FR_OK) { remove_files(); return fr == FR_DENIED ? "The SD card is full" : "SD card error"; }
    memset(saved, 0, sizeof saved);
    memset(sect, 0, sizeof sect);
    count = work = 0;
    trusted = true;
    image = img;
    return NULL;
}

const char *pm_undo_back(void)
{
    look();
    if (!usable()) return "There is no snapshot";
    if (hd.h.state != UNDO_ACTIVE || checking) return "Already asked";
    work = 0;
    retries = wrong = 0;
    cached = 0;
    bad = false;
    checking = true;
    return NULL;
}

const char *pm_undo_cancel(void)
{
    look();
    if (!usable()) return "There is no snapshot";
    if (hd.h.state == UNDO_ROLLING) return "Too late, C: is going back";
    checking = false;
    if (hd.h.state == UNDO_ARMED) {
        hd.h.state = UNDO_ACTIVE;
        if (put_head() != FR_OK) { hd.h.state = UNDO_ARMED; return "SD card error"; }
    }
    return NULL;
}

bool pm_undo_owns(const FIL *f)
{
    look();
    return usable() && f->obj.fs == idx.obj.fs && f->obj.sclust && f->obj.sclust == hd.h.clust;
}

void pm_undo_info(undo_info_t *i)
{
    look();
    memset(i, 0, sizeof *i);
    i->path = "";
    if (!opened) return;
    i->state = checking ? UNDO_CHECKING : (undo_state_t)hd.h.state;
    i->reason = (undo_reason_t)hd.h.reason;
    i->time = hd.h.time;
    i->blocks = count;
    i->done = work;
    i->attached = image != NULL;
    i->path = hd.h.path;
}
