/* Disk images with a long name.
 * The configuration (shared with the BIOS, and saved) has 13 characters for a name, without the extension.
 * A longer name is given to the BIOS and saved as a short one, and the file is found from it when it is mounted :
 *   "SB16 Driver Disk 1" -> "SB16 Dr~isk 1"  : 7 first characters, ~, 5 last ones
 *                           "SB16 Dr~~4F2A"  : if two images of the folder would have the same one
 */
#ifndef PM_NAMES_H
#define PM_NAMES_H
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#define PM_NAME_SHORT 13                     // Maximum in the configuration
#define PM_NAME_LONG  48                     // Maximum for a file, without the extension
#define PM_IMAGE_PATH 136                    // "0:/FLOPPY/" + folder (63) + name + extension

#ifdef __cplusplus
extern "C" {
#endif
uint16_t pm_name_hash(const char *name, size_t n);
void pm_name_short(const char *name, size_t n, bool same, char out[PM_NAME_SHORT + 1]);
bool pm_name_is(const char *name, size_t n, const char *wanted);      // This file is the one of the configuration

// Path of the image of the configuration, without its extension. root : "0:/HDD/", dir : with its last '/', ext2 : can be NULL
// False if two files have this short name. The SD must be enabled
bool pm_image_path(char *out, size_t size, const char *root, const char *dir, const char *name, const char *ext1, const char *ext2);
// Name for the configuration of a file of this folder
void pm_image_short(const char *root, const char *dir, const char *name, size_t n, const char *ext1, const char *ext2, char out[PM_NAME_SHORT + 1]);
// Complete name for the user, or the short one if it is not known. Does not read the SD
const char *pm_image_full(const char *root, const char *dir, const char *name);
#ifdef __cplusplus
}
#endif
#endif
