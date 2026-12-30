/* The fixed text of the BIOS setup menu, drawn by the PicoMEM (CMD_BIOS_DRAW_MENU).
 * The BIOS keeps the keys, the values and the cursor : pmbios/bios_menu.asm uses the same positions and block numbers.
 */
#pragma once
#include <stdint.h>

enum {
    BT_PAGE = 0,        // 0-5 : title of the page, selected, then the page
    BT_MAIN = 6,        // Top and bottom lines, titles
    BT_NO_PSRAM,
    BT_NO_EMS,
    BT_NO_SD,
    BT_SAVE,            // "Save the configuration?"
    BT_UNDO,            // Nothing to draw : the configuration is again as it was when BT_MAIN was drawn
    BT_TITLE = 16       // 16-21 : title of the page, not selected
};

void pm_bios_draw(uint8_t block);
void pm_app_memspeed(uint32_t card, uint16_t pc_kb);   // Tools page. card : address of the PicoMEM BIOS, pc_kb : RAM of the PC
