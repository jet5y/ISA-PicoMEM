/* PicoMEM web page : Change the floppy images, find the images in use.
 * Called from the Core 0 main loop, so never during a BIOS disk command.
 */
#include <stdio.h>
#include <string.h>
#include <strings.h>
#if PM_WEB_PSRAM
#include "pm_proxy.h"
extern "C" int ne2000_report(char *b, size_t size);      // ne2000.c
#endif
#include "ff.h"
#include "../pm_defines.h"
#include "../pm_gvars.h"
#include "../pm_debug.h"
#include "../pm_libs/pm_pccmd.h"
#include "dev_audiomix.h"
#include "pico/time.h"
#include "../dosbox/bios_disk.h"
#include "../pm_libs/pm_disk.h"
#include <stddef.h>
#include "web_floppy.h"
#include "web_screen.h"
#include "../pm_libs/pm_names.h"
#include "web_samefile.h"
#include "../pm_libs/pm_undo.h"
#include "../pm_libs/pm_edit.h"

extern bool INT13_CDFDD_Active(void);              // bios_disk.cpp
extern "C" bool pm_dfs_file_opened(const FIL *f);     // my_etherdfs/fs.c
extern "C" bool cdi_file_opened(const FIL *f);        // cdrom_image_backend.c
extern "C" uint32_t cd_image_size_mb(const char *fullpath);
extern "C" bool dev_cdr_installed();                  // dev_cdrom_mke.cpp
extern "C" void dev_cdr_mount_from_config();
extern "C" bool PM_EnableSD(void);
extern volatile uint8_t g_fdd_media_changed[2];   // bios_disk.cpp : INT 13h "disk changed" flags

extern "C" int mke_report(char *b, int size);          // mke.c
extern volatile uint8_t PM_Status, PM_Command;
extern uint8_t PM_Int13h_LEDCount;
extern uint32_t PM_DiskLED_LastUs, PCC_API_STATUS;
extern uint32_t PM_Int13h_Nb, PM_Int13h_MaxUs;
extern uint64_t PM_Int13h_TotalUs;
int pm_disk_report(char *b, int size);
extern "C" int dfs_report(char *b, int size);
uint32_t pm_disk_slow(uint8_t n, bool *memory);

// Text of the main page about a hard disk image without map. false: no problem
bool web_hdd_warning(uint8_t d, char *b, size_t size)
{
    bool memory = false;
    uint32_t nb = pm_disk_slow(d, &memory);
    if (!nb) return false;
    if (memory) snprintf(b, size, "SLOW NOW: not enough memory on the PicoMEM. Eject the CD, then restart the PC");
      else snprintf(b, size, "SLOW: this image is in %lu pieces on the card. Duplicate it, then use the copy", (unsigned long)nb);
    return true;
}

extern "C" int pm_wifi_report(char *b, int size);
extern "C" uint32_t sd_ra_hits, sd_ra_fills;     // sd_card_spi.c

int web_report(char *b, int size)
{
    int n = snprintf(b, size, "Command %02X, status %02X, running %02X. PC state %02X, card state %02X, PC command %02X, waiting for %lu, source %u\nLast disk request: %lu ms ago (count %u). Sound devices: %lX\n",
                     PM_Command, PM_Status, BV_CmdRunning, PCCR_PCSTATE, PCCR_PMSTATE, PCCR_CMD, (unsigned long)PCC_API_STATUS, BV_PCCMD_SOURCE,
                     (unsigned long)((time_us_32() - PM_DiskLED_LastUs) / 1000), PM_Int13h_LEDCount, (unsigned long)dev_audiomix.dev_active);
    extern char PM_StartInfo[];                    // pm_cmd.cpp
    n += snprintf(b + n, size - n, "Running for %lu s. Last start: %s\n", (unsigned long)(to_ms_since_boot(get_absolute_time()) / 1000), PM_StartInfo);
    n += snprintf(b + n, size - n, "Disk requests: %lu, average %lu us, longest %lu us\n", (unsigned long)PM_Int13h_Nb,
                  (unsigned long)(PM_Int13h_Nb ? PM_Int13h_TotalUs / PM_Int13h_Nb : 0), (unsigned long)PM_Int13h_MaxUs);
#if PM_WEB_PSRAM
    n += pm_proxy_report(b + n, size - n);
    n += ne2000_report(b + n, size - n);
#endif
    n += snprintf(b + n, size - n, "Read ahead: %lu sectors from memory, %lu reads\n", (unsigned long)sd_ra_hits, (unsigned long)sd_ra_fills);
    const web_screen_lost_t *l = &web_screen_lost;
    n += snprintf(b + n, size - n, "Signals not answered: %lu, answered later %lu. Last: requested %u, in service %u, source %u, %ld us after the previous, sent %ld us\n",
                  (unsigned long)l->count, (unsigned long)l->back, l->requested, l->service, l->source, (long)l->ack_to_raise_us, (long)l->sent_us);
    extern volatile uint32_t PM_IRQ_Resent;        // isa_irq.cpp
    n += snprintf(b + n, size - n, "Signals sent again: %lu\n", (unsigned long)PM_IRQ_Resent);
    PM_Int13h_Nb = 0; PM_Int13h_MaxUs = 0; PM_Int13h_TotalUs = 0;     // Since the last report
    extern volatile uint32_t PM_Step[2][16], PM_StepNb[2], PM_StepNow;                            // dev_picomem_io.cpp
    for (int k = 0; k < 2; k++) {
        const uint32_t nb = PM_StepNb[k], now = time_us_32() >> 10;
        n += snprintf(b + n, size - n, k ? "Last interrupts (%lu), ms ago:" : "Last steps (%lu), ms ago:", (unsigned long)nb);
        for (uint32_t i = nb < 16 ? 0 : nb - 16; i < nb; i++) {
            const uint32_t s = PM_Step[k][i & 15];
            n += snprintf(b + n, size - n, " %s%02lX %lu", k ? ((s >> 8 & 15) == 5 ? "+" : "-") : "", (unsigned long)(s & 255), (unsigned long)(((now - (s >> 12)) & 0xFFFFF) * 1024 / 1000));
        }
        n += snprintf(b + n, size - n, k ? "\n" : ". Now: %02lX %lu\n", (unsigned long)(PM_StepNow & 255), (unsigned long)(((now - (PM_StepNow >> 12)) & 0xFFFFF) * 1024 / 1000));
    }
    n += pm_wifi_report(b + n, size - n);
    extern uint32_t g_c0_longest[9];               // pm_cmd.cpp : web, USB, keyboard, MIDI, CD, SB, sound, timed work, PC command
    n += snprintf(b + n, size - n, "Longest wait in the card, us:");
    for (int i = 0; i < 9; i++) { n += snprintf(b + n, size - n, " %lu", (unsigned long)g_c0_longest[i]); g_c0_longest[i] = 0; }
    n += snprintf(b + n, size - n, "\n");
    n += pm_disk_report(b + n, size - n);
    n += dfs_report(b + n, size - n);
    if (dev_cdr_installed()) n += mke_report(b + n, size - n);
    return n;
}

static bool name_ok(const char *n)                // Same characters as CMD_FDD_Mount
{
    for (; *n; n++) {
        char c = *n;
        if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || strchr("._-~!#$%&()@^ ", c))) return false;
    }
    return true;
}

static bool length_ok(const char *name, size_t n) // Without the extension. The other characters are replaced in the short name
{
    return n <= PM_NAME_LONG && (n > PM_NAME_SHORT || name_ok(name));
}

static bool size_ok(FSIZE_t size)                 // Same sizes as the imageDisk object
{
    static const uint16_t kb[] = { 160, 180, 200, 320, 360, 400, 720, 1200, 1440, 2880 };
    for (unsigned i = 0; i < sizeof kb / sizeof kb[0]; i++)
        if (size / 1024 == kb[i] || size / 1024 == kb[i] + 1u) return true;
    return false;
}

static void eject(uint8_t d)
{
    f_close(&FDDfile[d]);
    if (imageDiskList[d] != NULL) { delete imageDiskList[d]; imageDiskList[d] = NULL; }
    PM_Config->FDD[d].size = 0;
    PM_Config->FDD[d].name[0] = 0;
    PM_Config->FDDPath[d][0] = 0;
    PM_Config->FDD_Attribute[d] = d;
    g_fdd_media_changed[d] = 1;
}

web_floppy_res_t web_floppy_set(uint8_t d, const char *path)
{
    static FIL f;                                 // Too big for the stack
    static char full[PM_IMAGE_PATH];
    if (d > 1) return WF_NAME;
    if (d == 0 && INT13_CDFDD_Active()) return WF_BUSY;    // Drive A: is the CD-ROM boot image
    if (!strcmp(path, "/")) { eject(d); pm_disk_update_fdd_nb(); return pm_SaveFloppyConfig() ? WF_OK : WF_NOT_SAVED; }

    // "/FLOPPY/" + folder with its last '/' (FDDPath) + name without extension (FDD.name)
    if (strncasecmp(path, "/FLOPPY/", 8) != 0) return WF_NAME;
    path += 8;
    const char *name = strrchr(path, '/');
    name = name ? name + 1 : path;
    size_t dir = (size_t)(name - path), n = strlen(name);
    if (n < 5 || strcasecmp(name + n - 4, ".img") != 0) return WF_NAME;
    n -= 4;
    if (dir >= sizeof PM_Config->FDDPath[d] || !length_ok(name, n)) return WF_NAME;
    snprintf(full, sizeof full, "0:/FLOPPY/%s", path);

    // Check the new image before to remove the current one
    FRESULT fr = f_open(&f, full, FA_READ);
    if (fr == FR_NO_FILE || fr == FR_NO_PATH || fr == FR_INVALID_NAME || fr == FR_DENIED) return WF_NOT_FOUND;
    if (fr != FR_OK) return WF_SD;
    FSIZE_t size = f_size(&f);
    DWORD start = f.obj.sclust;                   // Identify the file, whatever the way its name is written
    FATFS *vol = f.obj.fs;
    f_close(&f);
    if (!size_ok(size)) return WF_SIZE;
    for (int i = 0; i < 2; i++)
        if (imageDiskList[i] != NULL && FDDfile[i].obj.fs == vol && FDDfile[i].obj.sclust == start)
            return i == d ? WF_OK : WF_OTHER_DRIVE;        // Two drives writing to one file would damage it

    // Swap : DOS must see the drive "not ready" once, or it can keep the old directory (See bios_disk.cpp).
    // Also if the drive was emptied and DOS did not read it since.
    const bool swap = imageDiskList[d] != NULL || g_fdd_media_changed[d];
    eject(d);
    if (pm_mountfddimage(full, d) != 0 || imageDiskList[d] == NULL) { eject(d); pm_disk_update_fdd_nb(); return WF_SD; }
    memcpy(PM_Config->FDDPath[d], path, dir);
    PM_Config->FDDPath[d][dir] = 0;
    pm_image_short("0:/FLOPPY/", PM_Config->FDDPath[d], name, n, ".img", NULL, PM_Config->FDD[d].name);
    PM_Config->FDD[d].size = (uint16_t)(size / 1024);
    PM_Config->FDD_Attribute[d] = 0x80;           // PicoMEM image, on the SD
    pm_disk_update_fdd_nb();                      // Number of drives given by Int 13h, function 8
    g_fdd_media_changed[d] = swap ? 2 : 1;
    return pm_SaveFloppyConfig() ? WF_OK : WF_NOT_SAVED;   // Kept after a restart, as with the keyboard
}

void web_floppy_name(uint8_t d, char *text, size_t size)
{
    if (d == 0 && INT13_CDFDD_Active())       snprintf(text, size, "CD-ROM boot disk");
    else if (PM_Config->FDD_Attribute[d] & 0x80) snprintf(text, size, "%.63s%s%s", PM_Config->FDDPath[d], pm_image_full("0:/FLOPPY/", PM_Config->FDDPath[d], PM_Config->FDD[d].name),
                                                          PM_Config->FDD_Attribute[d] & 0x40 ? " (USB)" : "");
    else                                      snprintf(text, size, "no image");
}

// Number i of the mounted images (0-1 : Floppy, 2-5 : Hard disk), NULL if there is none
static const FIL *mounted(int i)
{
    if (imageDiskList[i] == NULL) return NULL;
    const FIL *f = i < 2 ? &FDDfile[i] : &HDDfile[i - 2];
    return f->obj.fs ? f : NULL;
}

/* Hard disks : The configuration is changed now, but the PC mounts the images only when it starts (CMD_HDD_Mount).
 * Until then, hdd_old keeps the names of the images still in use. */
static struct { bool changed; char name[14], path[64]; FATFS *fs; DWORD clust; } hdd_old[4];   // fs, clust : The new image

void web_hdd_mounted(void) { for (int i = 0; i < 4; i++) hdd_old[i].changed = false; }
bool web_hdd_changed(uint8_t d) { return hdd_old[d].changed; }

static bool hdd_text(const char *path, const char *name, const char *more, char *text, size_t size)
{
    if (!name[0]) snprintf(text, size, "no image");
      else snprintf(text, size, "%.63s%s%s", path, pm_image_full("0:/HDD/", path, name), more);
    return name[0] != 0;
}

bool web_hdd_name(uint8_t d, bool next, char *text, size_t size)
{
    if (!next && hdd_old[d].changed) return hdd_text(hdd_old[d].path, hdd_old[d].name, "", text, size);
    if ((PM_Config->HDD[d].size >> 8) == 0xFE) { snprintf(text, size, "hard disk %u of the PC", (PM_Config->HDD[d].size & 3) + 1u); return true; }
    return hdd_text(PM_Config->HDDPath[d], PM_Config->HDD[d].name,
                    PM_Config->HDD_Attribute[d] & 0x40 ? " (USB)" : next || mounted(d + 2) ? "" : " (not found when the PC started)", text, size);
}

static FRESULT hdd_open(FIL *f, uint8_t d)        // Next image of this disk
{
    static char p[PM_IMAGE_PATH];
    pm_image_path(p, sizeof p - 4, "0:/HDD/", PM_Config->HDDPath[d], PM_Config->HDD[d].name, ".img", ".vhd");
    strcat(p, ".img");
    FRESULT fr = f_open(f, p, FA_READ);
    if (fr != FR_NO_FILE) return fr;
    strcpy(p + strlen(p) - 3, "vhd");
    return f_open(f, p, FA_READ);
}

bool web_hdd_new_ok(const char *path)
{
    if (strncasecmp(path, "/HDD/", 5) != 0) return false;
    path += 5;
    size_t n = strlen(path);
    return n > 4 && n - 4 <= PM_NAME_LONG && strcasecmp(path + n - 4, ".img") == 0 && !strchr(path, '/') && name_ok(path);
}

web_floppy_res_t web_hdd_set(uint8_t d, const char *path)
{
    static FIL f;                                 // Too big for the stack
    static FILINFO fi;
    static char full[PM_IMAGE_PATH], new_path[64], new_name[14];
    static uint8_t foot[512];
    if (d > 3) return WF_NAME;
    new_path[0] = new_name[0] = 0;
    uint16_t mb = 0;
    FATFS *vol = NULL;
    DWORD start = 0;
    if (strcmp(path, "/") != 0) {
        // "/HDD/" + folder with its last '/' (HDDPath) + name without extension (HDD.name)
        if (strncasecmp(path, "/HDD/", 5) != 0) return WF_NAME;
        path += 5;
        const char *name = strrchr(path, '/');
        name = name ? name + 1 : path;
        size_t dir = (size_t)(name - path), n = strlen(name);
        if (n < 5) return WF_NAME;
        n -= 4;
        const bool vhd = strcasecmp(name + n, ".vhd") == 0;
        if ((!vhd && strcasecmp(name + n, ".img") != 0) || dir >= sizeof new_path || !length_ok(name, n)) return WF_NAME;
        memcpy(new_path, path, dir); new_path[dir] = 0;

        snprintf(full, sizeof full, "0:/HDD/%s", path);
        FRESULT fr = f_stat(full, &fi);
        if (fr == FR_NO_FILE || fr == FR_NO_PATH || fr == FR_INVALID_NAME || (fr == FR_OK && (fi.fattrib & AM_DIR))) return WF_NOT_FOUND;
        if (fr != FR_OK) return WF_SD;
        if (fi.fattrib & AM_RDO) return WF_READ_ONLY;       // Mounted for reading and writing
        if (fi.fsize < 1024 * 1024 || fi.fsize % 512 || fi.fsize > 0xFFFFFFFFu) return WF_SIZE;
        mb = (uint16_t)(fi.fsize >> 20);
        if ((fr = f_open(&f, full, FA_READ)) != FR_OK) return WF_SD;
        vol = f.obj.fs; start = f.obj.sclust;
        UINT got = 512;
        if (vhd && (fr = f_lseek(&f, fi.fsize - 512)) == FR_OK) fr = f_read(&f, foot, 512, &got);
        f_close(&f);
        if (fr != FR_OK || got != 512) return WF_SD;
        if (vhd) {
            if (memcmp(foot, "conectix", 8) != 0 || foot[60] || foot[61] || foot[62] || foot[63] != 2) return WF_VHD;   // Fixed size only
            strcpy(full + strlen(full) - 3, "img");          // This one would be used
            if (f_stat(full, &fi) == FR_OK) return WF_TWIN;
        }
        pm_image_short("0:/HDD/", new_path, name, n, ".img", ".vhd", new_name);
        for (uint8_t i = 0; i < 4; i++) {         // Two disks writing to one file would damage it
            if (i == d || !PM_Config->HDD[i].name[0] || (PM_Config->HDD[i].size >> 8) == 0xFE || (PM_Config->HDD_Attribute[i] & 0x40)) continue;
            if (hdd_open(&f, i) != FR_OK) continue;
            const bool same = f.obj.fs == vol && f.obj.sclust == start;
            f_close(&f);
            if (same) return WF_OTHER_DRIVE;
        }
    }

    static FSizeName_t was;                       // To cancel if it can't be saved
    static char was_path[64];
    was = PM_Config->HDD[d];
    memcpy(was_path, PM_Config->HDDPath[d], sizeof was_path);
    const uint8_t was_attr = PM_Config->HDD_Attribute[d];
    PM_Config->HDD[d].size = mb;
    strcpy(PM_Config->HDD[d].name, new_name);
    strcpy(PM_Config->HDDPath[d], new_path);
    PM_Config->HDD_Attribute[d] &= (uint8_t)~0x40;          // On the SD
    if (!pm_SaveHddConfig()) {
        PM_Config->HDD[d] = was;
        memcpy(PM_Config->HDDPath[d], was_path, sizeof was_path);
        PM_Config->HDD_Attribute[d] = was_attr;
        return WF_SD;
    }
    if (!hdd_old[d].changed) {
        const bool pc = (was.size >> 8) == 0xFE;
        snprintf(hdd_old[d].name, sizeof hdd_old[d].name, "%.13s", pc ? "PC hard disk" : mounted(d + 2) ? was.name : "");
        snprintf(hdd_old[d].path, sizeof hdd_old[d].path, "%.63s", pc || !mounted(d + 2) ? "" : was_path);
    }
    hdd_old[d].fs = vol;
    hdd_old[d].clust = start;
    // The image used now chosen again : No change
    hdd_old[d].changed = strcasecmp(hdd_old[d].name, new_name) != 0 || strcasecmp(hdd_old[d].path, new_path) != 0;
    return WF_OK;
}

bool web_image_in_use(const FIL *f)
{
    if (!f->obj.sclust) return false;             // Empty file
    for (int i = 0; i < 6; i++) {
        const FIL *m = mounted(i);
        if (m && m->obj.fs == f->obj.fs && m->obj.sclust == f->obj.sclust) return true;
    }
    return false;
}

static const FIL *bk_file;                      // Image of the PC, NULL : No backup
static FATFS *bk_fs;
static DWORD bk_clust;
static uint8_t bk_dirty[WEB_BACKUP_PARTS / 8];
static bool bk_touched;

static uint32_t writes[6];                       // Never 0 when the PC uses the image

void web_backup_write(const FIL *f, uint32_t pos)
{
    for (int i = 0; i < 6; i++) if (f == (i < 2 ? &FDDfile[i] : &HDDfile[i - 2])) writes[i]++;
    if (f != bk_file) return;
    bk_touched = true;
    pos /= WEB_BACKUP_PART;
    bk_dirty[pos / 8] |= (uint8_t)(1u << (pos % 8));
}

bool web_backup_begin(const FIL *f)
{
    bk_file = NULL;
    if (!f->obj.sclust || f_size(f) > (FSIZE_t)WEB_BACKUP_PART * WEB_BACKUP_PARTS || f_size(f) % 512) return false;
    for (int i = 0; i < 6; i++) {
        const FIL *m = mounted(i);
        if (!m || m->obj.fs != f->obj.fs || m->obj.sclust != f->obj.sclust) continue;
        memset(bk_dirty, 0, sizeof bk_dirty);
        bk_touched = false;
        bk_fs = f->obj.fs; bk_clust = f->obj.sclust;
        bk_file = m;
        return true;
    }
    return false;
}

bool web_backup_is(const FIL *f)
{
    // The PC must still use the same image : The writes of another one are not seen
    return bk_file && bk_file->obj.fs == bk_fs && bk_file->obj.sclust == bk_clust &&
           f->obj.fs == bk_fs && f->obj.sclust == bk_clust && web_image_in_use(f);
}

void web_backup_part(unsigned part) { bk_dirty[part / 8] &= (uint8_t)~(1u << (part % 8)); }

bool web_backup_touched(void) { return bk_touched; }

int web_backup_dirty(int part)
{
    for (; part < WEB_BACKUP_PARTS; part++) if (bk_dirty[part / 8] & (1u << (part % 8))) return part;
    return -1;
}

uint32_t web_image_writes(const FIL *f)
{
    if (!f->obj.sclust) return 0;
    for (int i = 0; i < 6; i++) {
        const FIL *m = mounted(i);
        if (m && m->obj.fs == f->obj.fs && m->obj.sclust == f->obj.sclust) return writes[i] + 1;
    }
    return 0;
}

bool web_image_maybe(const char *name, FSIZE_t size)
{
    for (int i = 0; i < 6; i++) {
        const FIL *m = mounted(i);
        if (!m || f_size(m) != size) continue;
        const char *n = i < 2 ? PM_Config->FDD[i].name : hdd_old[i - 2].changed ? hdd_old[i - 2].name : PM_Config->HDD[i - 2].name;
        const char *e = strrchr(name, '.');
        if (n[0] && e && pm_name_is(name, (size_t)(e - name), n)) return true;
    }
    return false;
}

bool web_hdd_next(const FIL *f)                   // Needed by the next start of the PC
{
    for (int i = 0; i < 4; i++)
        if (hdd_old[i].changed && hdd_old[i].fs == f->obj.fs && hdd_old[i].clust && hdd_old[i].clust == f->obj.sclust) return true;
    return false;
}

web_floppy_res_t web_cd_set(const char *path)
{
    static FILINFO fi;                            // Too big for the stack
    static char full[PM_IMAGE_PATH];
    if (!dev_cdr_installed()) return WF_BUSY;
    if (strcmp(path, "/") == 0) {
        PM_Config->CDR.name[0] = 0;
        PM_Config->CDR.size = 0;
        PM_Config->CDRPath[0] = 0;
    } else {
        if (strncasecmp(path, "/CDROM/", 7) != 0) return WF_NAME;
        path += 7;
        const char *name = strrchr(path, '/');
        name = name ? name + 1 : path;
        size_t dir = (size_t)(name - path), n = strlen(name);
        if (n < 5) return WF_NAME;
        n -= 4;
        const bool cue = strcasecmp(name + n, ".cue") == 0;
        if ((!cue && strcasecmp(name + n, ".iso") != 0) || dir >= sizeof PM_Config->CDRPath || !length_ok(name, n)) return WF_NAME;
        snprintf(full, sizeof full, "0:/CDROM/%s", path);
        FRESULT fr = f_stat(full, &fi);
        if (fr == FR_NO_FILE || fr == FR_NO_PATH || fr == FR_INVALID_NAME || (fr == FR_OK && (fi.fattrib & AM_DIR))) return WF_NOT_FOUND;
        if (fr != FR_OK) return WF_SD;
        const uint32_t mb = cd_image_size_mb(full);
        if (cue) {                                // The .iso would be used
            strcpy(full + strlen(full) - 3, "iso");
            if (f_stat(full, &fi) == FR_OK) return WF_TWIN;
        }
        memcpy(PM_Config->CDRPath, path, dir); PM_Config->CDRPath[dir] = 0;
        pm_image_short("0:/CDROM/", PM_Config->CDRPath, name, n, ".iso", ".cue", PM_Config->CDR.name);
        PM_Config->CDR.size = (uint16_t)mb;
    }
    dev_cdr_mount_from_config();
    const pm_cfg_part_t part[2] = {
        { offsetof(PMCFG_t, CDR),     &PM_Config->CDR,    sizeof PM_Config->CDR },
        { offsetof(PMCFG_t, CDRPath), PM_Config->CDRPath, sizeof PM_Config->CDRPath } };
    PM_EnableSD();                                // The mount can have given the bus back to the PSRAM
    return pm_SaveConfigParts(part, 2) ? WF_OK : WF_NOT_SAVED;
}

bool web_cd_name(char *text, size_t size)
{
    if (!dev_cdr_installed()) return false;
    if (!PM_Config->CDR.name[0]) snprintf(text, size, "no disc");
      else snprintf(text, size, "%.63s%s", PM_Config->CDRPath, pm_image_full("0:/CDROM/", PM_Config->CDRPath, PM_Config->CDR.name));
    return true;
}

bool web_file_busy(const FIL *f)
{
    return web_hdd_next(f) || web_image_in_use(f) || pm_dfs_file_opened(f) || cdi_file_opened(f);
}

static bool inside(const char *folder, const char *root, const char *sub)
{
    static char full[96];
    snprintf(full, sizeof full, "%s%.63s", root, sub);   // Ends with '/'
    size_t n = strlen(folder);
    return strncasecmp(full, folder, n) == 0 && full[n] == '/';
}

bool web_folder_busy(const char *path)
{
    for (int i = 0; i < 2; i++) if (mounted(i) && inside(path, "/FLOPPY/", PM_Config->FDDPath[i])) return true;
    for (int i = 0; i < 4; i++) {
        if (PM_Config->HDD[i].name[0] && inside(path, "/HDD/", PM_Config->HDDPath[i])) return true;
        if (mounted(i + 2) && hdd_old[i].changed && inside(path, "/HDD/", hdd_old[i].path)) return true;
    }
    return PM_Config->CDR.name[0] && inside(path, "/CDROM/", PM_Config->CDRPath);
}

// Snapshot of C:
extern char hdd_c_path[PM_IMAGE_PATH];                      // pm_disk.cpp

const char *web_undo_set(const char *what)
{
    if (strcmp(what, "/new") == 0) return mounted(2) ? pm_undo_create(&HDDfile[0], hdd_c_path) : "C: is not a disk image";
    if (strcmp(what, "/back") == 0) return pm_undo_back();
    if (strcmp(what, "/cancel") == 0) return pm_undo_cancel();
    if (strcmp(what, "/remove") == 0) return pm_undo_remove();
    return "Bad request";
}

// Waiting changes of CONFIG.SYS and AUTOEXEC.BAT, and the image used as C:
void web_edit_text(char *text, size_t size)
{
    char s[16];
    pm_edit_text(s, sizeof s);
    snprintf(text, size, "%s %s", s, mounted(2) && !strncmp(hdd_c_path, "0:", 2) ? hdd_c_path + 2 : "");
}

void web_undo_text(char *text, size_t size)
{
    undo_info_t i;
    pm_undo_info(&i);
    snprintf(text, size, "%d %d %lu %lu %lu %d %s", i.state, i.reason, (unsigned long)i.time, (unsigned long)i.blocks, (unsigned long)i.done,
             i.attached, i.path[0] ? i.path + 2 : "");
}
