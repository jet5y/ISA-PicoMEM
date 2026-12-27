// Compare two open files : FatFs does not lock the files here
#pragma once
#include <stdbool.h>
#include "ff.h"

static inline bool web_same_file(const FIL *a, const FIL *b)
{
    if (!a->obj.fs || a->obj.fs != b->obj.fs) return false;
    if (a->obj.sclust && a->obj.sclust == b->obj.sclust) return true;
    // Same directory entry : A file being created may have no cluster yet
    if (a->obj.fs->fs_type == FS_EXFAT) return a->obj.c_scl == b->obj.c_scl && a->obj.c_ofs == b->obj.c_ofs;
    return a->dir_sect == b->dir_sect && a->dir_ptr == b->dir_ptr;
}
