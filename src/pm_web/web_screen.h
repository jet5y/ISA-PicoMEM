/* The text screen and the keyboard of the PC, for the web page.
 *
 * The PicoMEM IRQ (IRQ_R_PCCMD) makes the BIOS wait for PC commands. They copy the BIOS variables and a small part
 * of the screen, then the program of the PC continues. All is called from the Core 0 main loop.
 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
#define SCREEN_MAX 8000                              // 80 x 50
#define SCREEN_HEAD 12

void web_screen_poll(void);
void web_screen_command(void);                       // Before each command of the PC : ends the request, or the two would mix
uint32_t web_screen_head(uint8_t *h);                // Fills SCREEN_HEAD bytes, returns the size of the text. Keeps the screen updated for 3 s
const uint8_t *web_screen_text(void);
bool web_screen_keys(const char *hex);               // 4 digits for each key : scan code, character. False : no room, or not valid
#ifdef __cplusplus
}
#endif
