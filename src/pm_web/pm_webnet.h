// PicoMEM web page : Connection of lwIP to the Wifi chip, next to the ne2000 emulation
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
bool pm_webnet_start(const uint8_t mac[6], const char *password, const char *zone);
void pm_webnet_poll(void);                                // From the main loop only
void pm_webnet_link(bool up);                             // From the Wifi driver (IRQ)
bool pm_webnet_rx(const uint8_t *frame, size_t len);      // From the Wifi driver (IRQ), true if the frame is not for DOS
bool pm_webnet_dos(const uint8_t *frame, size_t len);     // Frame sent by DOS, true if it was for the PicoMEM (secure page helper)
bool pm_webnet_ip(char *text, size_t size);               // False if there is no IP
extern volatile uint32_t pm_webnet_frames, pm_webnet_lost, pm_webnet_nomem, pm_webnet_downs, pm_webnet_txbad, pm_webnet_txlong;
#ifdef __cplusplus
}
#endif
