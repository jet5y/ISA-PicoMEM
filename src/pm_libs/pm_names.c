/* Disk images with a long name, see pm_names.h */
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include "ff.h"
#include "pm_names.h"

static uint8_t low(char c) { return (uint8_t)(c >= 'A' && c <= 'Z' ? c + 32 : c); }

static uint32_t hash_add(uint32_t h, const char *s, size_t n)
{
    while (n--) h = (h ^ low(*s++)) * 16777619u;
    return h;
}

uint16_t pm_name_hash(const char *name, size_t n)
{
    const uint32_t h = hash_add(2166136261u, name, n);
    return (uint16_t)(h >> 16 ^ h);
}

static char safe(char c)                     // Characters accepted by CMD_FDD_Mount
{
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || (c && strchr("._-~!#$%&()@^ ", c)) ? c : '_';
}

void pm_name_short(const char *name, size_t n, bool same, char out[PM_NAME_SHORT + 1])
{
    if (n <= PM_NAME_SHORT) { memcpy(out, name, n); out[n] = 0; return; }
    for (int i = 0; i < 7; i++) out[i] = safe(name[i]);
    out[7] = '~';
    if (same) snprintf(out + 8, 6, "~%04X", pm_name_hash(name, n));
      else { for (int i = 0; i < 5; i++) out[8 + i] = safe(name[n - 5 + i]); out[13] = 0; }
}

static bool image_name(const char *file, size_t *n, const char *ext1, const char *ext2)
{
    const size_t l = strlen(file);
    if (l < 5 || l > PM_NAME_LONG + 4) return false;
    *n = l - 4;
    return !strcasecmp(file + *n, ext1) || (ext2 && !strcasecmp(file + *n, ext2));
}

bool pm_name_is(const char *name, size_t n, const char *wanted)
{
    char s[PM_NAME_SHORT + 1];
    if (n > PM_NAME_LONG) return false;
    if (n <= PM_NAME_SHORT) return strlen(wanted) == n && !strncasecmp(name, wanted, n);
    pm_name_short(name, n, false, s);
    if (!strcasecmp(s, wanted)) return true;
    pm_name_short(name, n, true, s);
    return !strcasecmp(s, wanted);
}

// The last complete names, for the user : the SD is not read each time
static struct { uint32_t key; char name[PM_NAME_LONG + 1]; } known[8];
static uint8_t next_known;

static uint32_t key_of(const char *root, const char *dir, const char *name)
{
    uint32_t h = hash_add(2166136261u, root, strlen(root));
    h = hash_add(h, dir, strnlen(dir, 63));
    h = hash_add(h, name, strnlen(name, PM_NAME_SHORT));
    return h ? h : 1;
}

static void keep(uint32_t key, const char *name, size_t n)
{
    unsigned i;
    for (i = 0; i < 8 && known[i].key != key; i++) ;
    if (i == 8) { i = next_known; next_known = (uint8_t)((next_known + 1) % 8); }
    known[i].key = key;
    memcpy(known[i].name, name, n);
    known[i].name[n] = 0;
}

const char *pm_image_full(const char *root, const char *dir, const char *name)
{
    if (strnlen(name, PM_NAME_SHORT + 1) != PM_NAME_SHORT || name[7] != '~') return name;
    const uint32_t key = key_of(root, dir, name);
    for (unsigned i = 0; i < 8; i++) if (known[i].key == key) return known[i].name;
    return name;
}

static DIR dp;                               // Too big for the stack
static FILINFO fi;

static bool folder(const char *root, const char *dir)
{
    static char p[PM_IMAGE_PATH];
    const int n = snprintf(p, sizeof p, "%s%.63s", root, dir);
    if (n > 1 && p[n - 1] == '/') p[n - 1] = 0;
    return f_opendir(&dp, p) == FR_OK;
}

bool pm_image_path(char *out, size_t size, const char *root, const char *dir, const char *name, const char *ext1, const char *ext2)
{
    snprintf(out, size, "%s%.63s%.13s", root, dir, name);
    if (strnlen(name, PM_NAME_SHORT + 1) != PM_NAME_SHORT || name[7] != '~') return true;
    const size_t l = strlen(out);
    for (int i = 0; i < 2; i++) {            // A file with exactly this name
        const char *e = i ? ext2 : ext1;
        if (!e || l + 5 > size) continue;
        strcpy(out + l, e);
        const FRESULT fr = f_stat(out, &fi);
        out[l] = 0;
        if (fr == FR_OK) { keep(key_of(root, dir, name), name, PM_NAME_SHORT); return true; }
    }
    static char found[PM_NAME_LONG + 1];
    size_t n;
    bool two = false;
    found[0] = 0;
    if (!folder(root, dir)) return true;
    while (f_readdir(&dp, &fi) == FR_OK && fi.fname[0]) {
        if ((fi.fattrib & AM_DIR) || !image_name(fi.fname, &n, ext1, ext2) || n <= PM_NAME_SHORT || !pm_name_is(fi.fname, n, name)) continue;
        if (found[0] && (strlen(found) != n || strncasecmp(found, fi.fname, n))) two = true;
        memcpy(found, fi.fname, n);
        found[n] = 0;
    }
    f_closedir(&dp);
    if (two) return false;
    if (found[0]) {
        keep(key_of(root, dir, name), found, strlen(found));
        snprintf(out, size, "%s%.63s%s", root, dir, found);
    }
    return true;
}

void pm_image_short(const char *root, const char *dir, const char *name, size_t n, const char *ext1, const char *ext2, char out[PM_NAME_SHORT + 1])
{
    char s[PM_NAME_SHORT + 1];
    size_t m;
    pm_name_short(name, n, false, out);
    if (n <= PM_NAME_SHORT) { if (n == PM_NAME_SHORT) keep(key_of(root, dir, out), out, n); return; }
    bool same = false;
    if (folder(root, dir)) {
        while (!same && f_readdir(&dp, &fi) == FR_OK && fi.fname[0]) {
            if ((fi.fattrib & AM_DIR) || !image_name(fi.fname, &m, ext1, ext2) || (m == n && !strncasecmp(fi.fname, name, n))) continue;
            pm_name_short(fi.fname, m, false, s);
            same = !strcasecmp(s, out);
        }
        f_closedir(&dp);
    }
    if (same) pm_name_short(name, n, true, out);
    keep(key_of(root, dir, out), name, n);
}
