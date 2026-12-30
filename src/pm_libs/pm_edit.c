/* Changes of CONFIG.SYS and AUTOEXEC.BAT, see pm_edit.h */
#include "pm_edit.h"
#include "pm_undo.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>

typedef struct { char magic[8]; uint32_t size, count; char path[112]; uint8_t spare[384]; } edit_head_t;       // path : "/HDD/NAME.IMG"
typedef struct { uint32_t sector; uint16_t from, len; uint32_t spare[2]; uint8_t before[512], after[512]; } edit_rec_t;
_Static_assert(sizeof(edit_head_t) == 512 && sizeof(edit_rec_t) == 1040, "size");
#define MAX_REC 80

typedef union { edit_head_t h; struct { edit_rec_t r; uint8_t sect[512]; } b; } work_t;

static uint8_t result[PM_EDIT_FILES];

static void name_of(char *s, size_t n, int i) { snprintf(s, n, "0:/PMEDIT%d.DAT", i + 1); }

static bool get(FIL *f, void *b, UINT n) { UINT got = 0; return f_read(f, b, n, &got) == FR_OK && got == n; }

// After an error, FatFs refuses any access : from the start
static bool failed(FIL *f) { f->err = 0; f_lseek(f, 0); return false; }

static bool sector(FIL *img, uint32_t s, uint8_t *b, bool write)
{
    UINT n = 0;
    if (f_lseek(img, (FSIZE_t)s * 512) != FR_OK) return failed(img);
    const FRESULT fr = write ? f_write(img, b, 512, &n) : f_read(img, b, 512, &n);
    return (fr == FR_OK && n == 512) || failed(img);
}

static pm_edit_res_t one(FIL *f, FIL *img, const char *path, work_t *w)
{
    if (!get(f, &w->h, 512)) return PE_ERROR;
    const uint32_t count = w->h.count, sectors = (uint32_t)(f_size(img) / 512);
    w->h.path[sizeof w->h.path - 1] = 0;
    if (memcmp(w->h.magic, "PMEDIT1", 8) || !count || count > MAX_REC || f_size(f) != 512 + (FSIZE_t)count * sizeof(edit_rec_t) ||
        w->h.size != (uint32_t)f_size(img) || strcmp(w->h.path, path) || !(img->flag & FA_WRITE)) return PE_CHANGED;
    edit_rec_t *r = &w->b.r;
    for (int pass = 0; pass < 2; pass++) {   // First, everything is checked
        if (f_lseek(f, 512) != FR_OK) return PE_ERROR;
        for (uint32_t i = 0; i < count; i++) {
            if (!get(f, r, sizeof *r)) return PE_ERROR;
            if (!r->sector || r->sector >= sectors || r->from >= 512 || !r->len || r->len > 512 - r->from) return PE_CHANGED;
            if (!sector(img, r->sector, w->b.sect, false)) return PE_ERROR;
            uint8_t *p = w->b.sect + r->from;
            const bool same = !memcmp(p, r->after + r->from, r->len);
            if (!pass && !same && memcmp(p, r->before + r->from, r->len)) return PE_CHANGED;
            if (!pass || same) continue;
            memcpy(p, r->after + r->from, r->len);
            web_backup_write(img, r->sector * 512);
            pm_undo_write(img, r->sector * 512);
            if (!sector(img, r->sector, w->b.sect, true)) return PE_ERROR;
        }
    }
    return PE_DONE;
}

void pm_edit_apply(FIL *img, const char *path)
{
    char name[20];
    if (!strncmp(path, "0:", 2)) path += 2;
    for (int i = 0; i < PM_EDIT_FILES; i++) {
        name_of(name, sizeof name, i);
        if (f_stat(name, NULL) != FR_OK) continue;   // The result of the last change is kept
        struct { FIL f; work_t w; } *m = malloc(sizeof *m);   // Too big for the stack
        pm_edit_res_t res = PE_ERROR;
        if (m && f_open(&m->f, name, FA_READ) == FR_OK) {
            res = one(&m->f, img, path, &m->w);
            f_close(&m->f);
        }
        free(m);
        if (res != PE_ERROR && f_unlink(name) != FR_OK) res = PE_ERROR;
        result[i] = (uint8_t)res;            // After an error it is tried again at the next start
    }
}

void pm_edit_text(char *text, size_t size)
{
    bool wait[PM_EDIT_FILES];
    char name[20];
    for (int i = 0; i < PM_EDIT_FILES; i++) {
        name_of(name, sizeof name, i);
        wait[i] = f_stat(name, NULL) == FR_OK;
    }
    snprintf(text, size, "%d %d %d %d", wait[0], result[0], wait[1], result[1]);
}
