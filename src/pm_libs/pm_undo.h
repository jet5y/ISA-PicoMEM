/* Snapshot of a hard disk image.
 *
 * Before the first change of each block of 32 KB, the old block is added to UNDO_DAT, then to the index UNDO_IDX.
 * To go back, the old blocks are written to the image when the PC starts, before DOS reads anything. It can be
 * stopped at any time (power off) : it starts again from the beginning, with the same result.
 * Only FatFs is used : can be tested on a PC. The SD must be enabled, and all the calls come from the Core 0 main loop.
 */
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "ff.h"
#ifdef __cplusplus
extern "C" {
#endif

#define UNDO_IDX_NAME "PMUNDO.IDX"
#define UNDO_DAT_NAME "PMUNDO.DAT"

typedef enum {
    UNDO_NONE = 0,
    UNDO_ACTIVE,            // The changes are recorded
    UNDO_ARMED,             // Same, and goes back when the PC starts
    UNDO_ROLLING,           // Going back, or stopped during it
    UNDO_LOST,              // Can't be used any more, see the reason
    UNDO_CHECKING = 10      // Active, the saved blocks are read before UNDO_ARMED. Not written to the SD
} undo_state_t;

typedef enum { UR_NONE = 0, UR_FULL, UR_ERROR, UR_OUTSIDE, UR_DAMAGED, UR_WENT_BACK, UR_RETRY } undo_reason_t;

typedef struct {
    undo_state_t state;
    undo_reason_t reason;
    uint32_t time;          // Of the snapshot, as get_fattime()
    uint32_t blocks;        // Saved, 32 KB each
    uint32_t done;          // Checked or written, for the progress
    bool attached;          // The PC uses this image
    const char *path;       // "0:/HDD/NAME.IMG"
} undo_info_t;

void pm_undo_detach(void);                                       // Before the images are closed
void pm_undo_attach(FIL *img, const char *path, uint32_t stamp); // Image mounted. stamp : fdate << 16 | ftime, read before
bool pm_undo_mounted(void);                                      // All the images are mounted. True : pm_undo_poll goes back now, the PC must wait
bool pm_undo_poll(void);                                         // Some more work. False if there is nothing to do
void pm_undo_write(FIL *img, uint32_t pos);                      // Before each sector written by the PC

const char *pm_undo_create(FIL *img, const char *path);          // Replaces the previous one. NULL : Ok, or the error
const char *pm_undo_back(void);                                  // Check the blocks, then go back at the next start
const char *pm_undo_cancel(void);
const char *pm_undo_remove(void);
bool pm_undo_owns(const FIL *f);                                 // The snapshot is for this file
bool pm_undo_busy(void);                                         // pm_undo_poll has work
void pm_undo_info(undo_info_t *i);

extern void web_backup_write(const FIL *f, uint32_t pos);        // web_floppy.cpp
#ifdef __cplusplus
}
#endif
