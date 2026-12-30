// PicoMEM web page : Disk images in the PC drives
#pragma once
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include "ff.h"
#ifdef __cplusplus
extern "C" {
#endif
typedef enum { WF_OK = 0, WF_NOT_FOUND, WF_NAME, WF_SIZE, WF_OTHER_DRIVE, WF_BUSY, WF_SD, WF_NOT_SAVED, WF_VHD, WF_TWIN, WF_READ_ONLY } web_floppy_res_t;

// path : Full path of the image, like "/FLOPPY/GAMES/DISK1.IMG", "/" to eject. The SD must be enabled.
// Like Ctrl+Shift+F2, the change is saved in the configuration (WF_NOT_SAVED : only for this session)
web_floppy_res_t web_floppy_set(uint8_t drive, const char *path);
void web_floppy_name(uint8_t drive, char *text, size_t size);   // Text for the user

// Hard disk images, used after the next start of the PC. disk : 0 to 3. path : like "/HDD/DOS.IMG", "/" for none.
// The images used now are not changed
web_floppy_res_t web_hdd_set(uint8_t disk, const char *path);
bool web_hdd_new_ok(const char *path);                          // The name of a new image can be used : "/HDD/NAME.IMG"
bool web_hdd_name(uint8_t disk, bool next, char *text, size_t size);  // Text for the user, now or after a restart. False if there is no disk
bool web_hdd_warning(uint8_t disk, char *b, size_t size);      // Why it is slow. false: no problem
bool web_hdd_changed(uint8_t disk);                             // Another image after the next restart
void web_hdd_mounted(void);                                     // The PC starts : The images of the configuration are in use

// Images mounted as floppy or hard disk
// Backup of an image while the PC uses it, in parts of 16 MB. The parts written by the PC are remembered : read again
#define WEB_BACKUP_PART  0x1000000u
#define WEB_BACKUP_PARTS 256                                    // 4 GB, the biggest image
void web_backup_write(const FIL *f, uint32_t pos);              // Called for each sector written by the PC
bool web_backup_begin(const FIL *f);                            // False if the image is not in use, or too big
bool web_backup_is(const FIL *f);                               // The backup of this image is in progress
void web_backup_part(unsigned part);                            // This part is going to be read
bool web_backup_touched(void);                                  // The PC has written since the start
bool web_hdd_next(const FIL *f);                                // Not used now, but by the next start of the PC

// CD-ROM image : like "/CDROM/GAMES/DISC.CUE", "/" to eject. The SD must be enabled
web_floppy_res_t web_cd_set(const char *path);
int  web_report(char *text, int size);                           // What the PC and the card are doing, when the PC is blocked
bool web_cd_name(char *text, size_t size);                      // False if the CD drive is off
int  web_backup_dirty(int part);                                // Next part to read again, from this one. -1 : None
const char *web_undo_set(const char *what);                      // "/new", "/back", "/cancel", "/remove". NULL : Ok, or the error. The SD must be enabled
void web_edit_text(char *text, size_t size);                     // Changes of CONFIG.SYS and AUTOEXEC.BAT, for the page
void web_undo_text(char *text, size_t size);                     // Snapshot, for the page
bool web_image_in_use(const FIL *f);                            // Exact, for an open file
uint32_t web_image_writes(const FIL *f);                        // Changes each time the PC writes to this image
bool web_file_busy(const FIL *f);                               // Same, with the CD-ROM images and the files opened by DOS
bool web_folder_busy(const char *path);                         // Contains a mounted image, like "/FLOPPY/GAMES"
bool web_image_maybe(const char *name, FSIZE_t size);           // Fast check, to not open every file of a folder
#ifdef __cplusplus
}
#endif
