// The SD drive of PMDFS is the folder SHARED of the SD card, and nothing else :
// FatFs does not lock the files here, so DOS could destroy the disk image it is running from
#pragma once
#include <stdbool.h>
#include <string.h>
#include <strings.h>
#include "ff.h"

#define DFS_SD_ROOT "0:/SHARED"

static bool dfs_sep(char c) { return c == '/' || c == '\\' || c == 0; }

// Length of the drive's root at the start of the path, 0 : Not allowed
static size_t dfs_root_len(const char *p)
{
    size_t n = sizeof DFS_SD_ROOT - 1;
    if (strncmp(p, "1:", 2) == 0 && dfs_sep(p[2])) n = 2;                          // USB : All of it
    else if (strncasecmp(p, DFS_SD_ROOT, n) != 0 || !dfs_sep(p[n])) return 0;
    for (const char *s = p + n; *s; s++)                                           // FatFs follows ".."
        if (dfs_sep(*s) && s[1] == '.' && (dfs_sep(s[2]) || (s[2] == '.' && dfs_sep(s[3])))) return 0;
    return n;
}

static bool dfs_is_root(const char *p)
{
    size_t n = dfs_root_len(p);
    if (!n) return false;
    p += n;
    while (*p == '/' || *p == '\\') p++;
    return *p == 0;
}

static bool dfs_ok(const char *p)     { return dfs_root_len(p) != 0; }             // Can be read
static bool dfs_change(const char *p) { return dfs_ok(p) && !dfs_is_root(p); }     // Can be changed

// Is b in the folder a ? A folder moved into itself is lost
static bool dfs_inside(const char *a, const char *b)
{
    for (;; a++, b++) {
        while (dfs_sep(*a) && *a && dfs_sep(a[1])) a++;      // "//" is "/"
        while (dfs_sep(*b) && *b && dfs_sep(b[1])) b++;
        if (*a == 0) return dfs_sep(*b) && *b;
        if (dfs_sep(*a) && dfs_sep(*b) && *b) continue;
        if (*b == 0 || strncasecmp(a, b, 1) != 0) return false;
    }
}
