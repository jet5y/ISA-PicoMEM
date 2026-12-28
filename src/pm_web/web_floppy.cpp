/* PicoMEM web page : Change the floppy images, find the images in use.
 * Called from the Core 0 main loop, so never during a BIOS disk command.
 */
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include "ff.h"
#include "../pm_defines.h"
#include "../dosbox/bios_disk.h"
#include "../pm_libs/pm_disk.h"
#include "web_floppy.h"
#include "web_samefile.h"

extern bool INT13_CDFDD_Active(void);              // bios_disk.cpp
extern "C" bool pm_dfs_file_opened(const FIL *f);     // my_etherdfs/fs.c
extern "C" bool cdi_file_opened(const FIL *f);        // cdrom_image_backend.c
extern volatile uint8_t g_fdd_media_changed[2];   // bios_disk.cpp : INT 13h "disk changed" flags

static bool name_ok(const char *n)                // Same characters as CMD_FDD_Mount
{
    for (; *n; n++) {
        char c = *n;
        if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || strchr("._-~!#$%&()@^ ", c))) return false;
    }
    return true;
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
    static char full[96];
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
    if (n >= sizeof PM_Config->FDD[d].name || dir >= sizeof PM_Config->FDDPath[d] || !name_ok(name)) return WF_NAME;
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
    memcpy(PM_Config->FDD[d].name, name, n);
    PM_Config->FDD[d].name[n] = 0;
    PM_Config->FDD[d].size = (uint16_t)(size / 1024);
    PM_Config->FDD_Attribute[d] = 0x80;           // PicoMEM image, on the SD
    pm_disk_update_fdd_nb();                      // Number of drives given by Int 13h, function 8
    g_fdd_media_changed[d] = swap ? 2 : 1;
    return pm_SaveFloppyConfig() ? WF_OK : WF_NOT_SAVED;   // Kept after a restart, as with the keyboard
}

void web_floppy_name(uint8_t d, char *text, size_t size)
{
    if (d == 0 && INT13_CDFDD_Active())       snprintf(text, size, "CD-ROM boot disk");
    else if (PM_Config->FDD_Attribute[d] & 0x80) snprintf(text, size, "%.63s%.13s%s", PM_Config->FDDPath[d], PM_Config->FDD[d].name,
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

void web_backup_write(const FIL *f, uint32_t pos)
{
    if (f != bk_file) return;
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

int web_backup_dirty(int part)
{
    for (; part < WEB_BACKUP_PARTS; part++) if (bk_dirty[part / 8] & (1u << (part % 8))) return part;
    return -1;
}

bool web_image_maybe(const char *name, FSIZE_t size)
{
    for (int i = 0; i < 6; i++) {
        const FIL *m = mounted(i);
        if (!m || f_size(m) != size) continue;
        const char *n = i < 2 ? PM_Config->FDD[i].name : PM_Config->HDD[i - 2].name;
        size_t l = strlen(n);
        if (l && strncasecmp(name, n, l) == 0 && name[l] == '.') return true;
    }
    return false;
}

bool web_file_busy(const FIL *f)
{
    return web_image_in_use(f) || pm_dfs_file_opened(f) || cdi_file_opened(f);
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
    for (int i = 0; i < 6; i++)
        if (mounted(i) && inside(path, i < 2 ? "/FLOPPY/" : "/HDD/", i < 2 ? PM_Config->FDDPath[i] : PM_Config->HDDPath[i - 2])) return true;
    return PM_Config->CDR.name[0] && inside(path, "/CDROM/", PM_Config->CDRPath);
}
