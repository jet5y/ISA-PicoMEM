/* Firmware update from the SD card (PicoMEM 2 only)
 * 1. The web page adds PMUPDATE.UF2 to the SD and checks all of it
 * 2. pm_update_restart() : the board restarts, pm_update_boot() is the first thing done
 * 3. The new firmware is written to the second half of the flash and checked. Error : the old one starts, unchanged
 * 4. A code in RAM copies it to the first half, and restarts
 * Only a power off during 4 needs a new programming with the USB cable. The OTP is never written.
 */
#pragma once
#include <stdint.h>
#include <stdbool.h>
#ifdef __cplusplus
extern "C" {
#endif
#define PM_FW_NAME     "unofficial 4 test 2, 28 December 2026"
#define PM_UPDATE_FILE "0:/PMUPDATE.UF2"

void pm_update_restart(uint32_t crc);       // Never returns
bool pm_update_pending(void);
void pm_update_boot(void);                  // Never returns. The GPIO must be initialised
const char *pm_update_result(void);         // Of the last update, "" if none since the power on
#ifdef __cplusplus
}
#endif
