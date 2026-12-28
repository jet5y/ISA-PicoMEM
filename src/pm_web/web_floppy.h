// PicoMEM web page : Disk images in the PC drives
#pragma once
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include "ff.h"
#ifdef __cplusplus
extern "C" {
#endif
typedef enum { WF_OK = 0, WF_NOT_FOUND, WF_NAME, WF_SIZE, WF_OTHER_DRIVE, WF_BUSY, WF_SD, WF_NOT_SAVED } web_floppy_res_t;

// path : Full path of the image, like "/FLOPPY/GAMES/DISK1.IMG", "/" to eject. The SD must be enabled.
// Like Ctrl+Shift+F2, the change is saved in the configuration (WF_NOT_SAVED : only for this session)
web_floppy_res_t web_floppy_set(uint8_t drive, const char *path);
void web_floppy_name(uint8_t drive, char *text, size_t size);   // Text for the user

// Images mounted as floppy or hard disk
bool web_image_in_use(const FIL *f);                            // Exact, for an open file
bool web_file_busy(const FIL *f);                               // Same, with the CD-ROM images and the files opened by DOS
bool web_folder_busy(const char *path);                         // Contains a mounted image, like "/FLOPPY/GAMES"
bool web_image_maybe(const char *name, FSIZE_t size);           // Fast check, to not open every file of a folder
#ifdef __cplusplus
}
#endif
