/* Changes of CONFIG.SYS and AUTOEXEC.BAT made by the web page.
 *
 * DOS keeps parts of the disk in memory : its files can't be changed while it runs. The page writes the sectors to
 * change to a file of the SD card, and they are written to the image when the PC starts, before DOS reads anything.
 * Nothing is changed if the disk is not the same as when the page read it.
 * Can be stopped at any time (power off) : it is done again at the next start, with the same result.
 */
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include "ff.h"
#ifdef __cplusplus
extern "C" {
#endif

#define PM_EDIT_FILES 2                      // PMEDIT1.DAT : CONFIG.SYS, PMEDIT2.DAT : AUTOEXEC.BAT
typedef enum { PE_NONE = 0, PE_DONE, PE_CHANGED, PE_ERROR } pm_edit_res_t;

// Start of the PC, image mounted. The SD must be enabled
void pm_edit_apply(FIL *img, const char *path);
// "<waiting> <result> <waiting> <result>", for the page. The SD must be enabled
void pm_edit_text(char *text, size_t size);

#ifdef __cplusplus
}
#endif
