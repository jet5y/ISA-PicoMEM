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

typedef struct {
    uint32_t count, back;                            // Requests not taken for one second, and taken after a new signal
    uint8_t requested, service, source;              // PM_IRR, PM_ISR and the request, at the first of them
    int32_t ack_to_raise_us, sent_us;                // From the end of the previous interrupt to the request, then to its signal
} web_screen_lost_t;
extern web_screen_lost_t web_screen_lost;

void web_screen_poll(void);
void web_screen_command(void);                       // Before each command of the PC : ends the request, or the two would mix
uint32_t web_screen_head(uint8_t *h);                // Fills SCREEN_HEAD bytes, returns the size of the text. Keeps the screen updated for 3 s
const uint8_t *web_screen_text(void);
bool web_screen_keys(const char *hex);               // 4 digits for each key : scan code, character. False : no room, or not valid
#ifdef __cplusplus
}
#endif
