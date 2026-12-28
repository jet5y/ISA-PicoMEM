#include <stdlib.h>
#include <string.h>
#include "pico/stdlib.h"
#include "hardware/flash.h"
#include "hardware/sync.h"
#include "hardware/watchdog.h"
#include "hardware/structs/psm.h"
#include "hardware/structs/sio.h"
#include "ff.h"
#include "../pm_defines.h"
#include "pm_board.h"
#include "../pm_boards/pmdev.h"
#include "pm_uf2.h"
#include "pm_update.h"

// Kept by a restart, lost at power off : An update never starts again by itself
#define SCR_STATE   watchdog_hw->scratch[0]
#define SCR_CRC     watchdog_hw->scratch[1]
#define ST_MAGIC    0x504D5500u             // 'PMU' + state
#define ST_MASK     0xFFFFFF00u
enum { U_START = 1, U_OK, U_SD, U_FILE, U_FLASH, U_COPY };

#define STAGE       UF2_MAX_IMG             // Second half of the flash
#define BLOCK       65536u
#define SECTOR      4096u
#define FLASH_READ(ofs) ((const uint8_t *)(XIP_NOCACHE_NOALLOC_BASE + (ofs)))   // Not from the cache

static_assert(PICO_FLASH_SIZE_BYTES >= 2 * UF2_MAX_IMG, "Flash too small for the update");

const char *pm_update_result(void)
{
    if ((SCR_STATE & ST_MASK) != ST_MAGIC) return "";
    switch (SCR_STATE & 0xFF) {
    case U_OK:    return "ok";
    case U_SD:    return "the SD card can't be read at the start";
    case U_FILE:  return "the file on the SD card has changed";
    case U_FLASH: return "error when writing to the flash";
    case U_COPY:  return "error during the last copy, use the USB cable";
    }
    return "interrupted";
}

bool pm_update_pending(void) { return SCR_STATE == (ST_MAGIC | U_START); }

void pm_update_restart(uint32_t crc)
{
    SCR_CRC = crc;
    SCR_STATE = ST_MAGIC | U_START;
    watchdog_reboot(0, 0, 10);
    while (true) tight_loop_contents();
}

static void __attribute__((noreturn)) finish(uint32_t state)
{
    SCR_STATE = ST_MAGIC | state;
    watchdog_reboot(0, 0, 10);
    while (true) tight_loop_contents();
}

static bool stage_write(uint32_t ofs, const uint8_t *data)      // One sector
{
    uint32_t at = STAGE + ofs;
    uint32_t irq = save_and_disable_interrupts();               // Their code is in the flash
    if (ofs % BLOCK == 0) flash_range_erase(at, BLOCK);
    flash_range_program(at, data, SECTOR);
    restore_interrupts(irq);
    gpio_xor_mask(1u << LED_PIN);
    return memcmp(FLASH_READ(at), data, SECTOR) == 0;
}

/* From here the firmware in use is replaced : only code and data in RAM or in the boot ROM.
 * No loop that the compiler can change to memcpy or memcmp : they are in the flash (volatile) */
static bool __no_inline_not_in_flash_func(same)(uint32_t a, uint32_t b, uint32_t size)
{
    const volatile uint32_t *x = (const volatile uint32_t *)FLASH_READ(a), *y = (const volatile uint32_t *)FLASH_READ(b);
    for (; size; size -= 4) if (*x++ != *y++) return false;
    return true;
}

static void __attribute__((noreturn)) __no_inline_not_in_flash_func(replace_firmware)(uint32_t size, uint32_t *buf)
{
    save_and_disable_interrupts();
    bool ok = false;
    for (int pass = 0; pass < 5 && !ok; pass++) {
        ok = true;
        for (uint32_t ofs = 0; ofs < size; ofs += BLOCK) {
            uint32_t n = size - ofs < BLOCK ? size - ofs : BLOCK;
            sio_hw->gpio_togl = 1u << LED_PIN;
            if (same(ofs, STAGE + ofs, n)) continue;
            flash_range_erase(ofs, BLOCK);
            for (uint32_t s = 0; s < n; s += SECTOR) {
                const volatile uint32_t *from = (const volatile uint32_t *)FLASH_READ(STAGE + ofs + s);
                for (uint32_t i = 0; i < SECTOR / 4; i++) ((volatile uint32_t *)buf)[i] = from[i];
                flash_range_program(ofs + s, (const uint8_t *)buf, SECTOR);
            }
            if (!same(ofs, STAGE + ofs, n)) ok = false;         // Done again at the next pass
        }
    }
    watchdog_hw->scratch[0] = ST_MAGIC | (ok ? U_OK : U_COPY);
    watchdog_hw->scratch[4] = 0;                                // Normal start
    psm_hw->wdsel = PSM_WDSEL_BITS & ~(PSM_WDSEL_ROSC_BITS | PSM_WDSEL_XOSC_BITS);
    watchdog_hw->ctrl = WATCHDOG_CTRL_TRIGGER_BITS;
    while (true) __asm volatile("nop");
}

void pm_update_boot(void)
{
    static FIL f;
    uint32_t crc = SCR_CRC;
    SCR_STATE = ST_MAGIC;                                       // Only one try
    hw_clear_bits(&watchdog_hw->ctrl, WATCHDOG_CTRL_ENABLE_BITS);

    uint8_t *in = (uint8_t *)malloc(SECTOR), *out = (uint8_t *)malloc(SECTOR);
    if (!in || !out) finish(U_FLASH);
    if (!PM_StartSD() || f_open(&f, PM_UPDATE_FILE, FA_READ) != FR_OK) finish(U_SD);

    pm_uf2_t u;
    pm_uf2_start(&u);
    uint32_t fill = 0, ofs = 0;
    while (true) {
        UINT got = 0;
        if (f_read(&f, in, SECTOR, &got) != FR_OK) finish(U_SD);
        if (!got) break;
        if (got % 512) finish(U_FILE);
        for (UINT i = 0; i < got; i += 512) {
            const uint8_t *d = pm_uf2_block(&u, in + i);
            if (u.bad) finish(U_FILE);
            if (!d) continue;
            memcpy(out + fill, d, 256);
            fill += 256;
            if (fill == SECTOR) {
                if (!stage_write(ofs, out)) finish(U_FLASH);
                ofs += SECTOR;
                fill = 0;
            }
        }
    }
    f_close(&f);
    if (!pm_uf2_ok(&u) || u.crc != crc) finish(U_FILE);
    if (fill) {
        memset(out + fill, 0xFF, SECTOR - fill);
        if (!stage_write(ofs, out)) finish(U_FLASH);
        ofs += SECTOR;
    }
    if (uf2_crc(0, FLASH_READ(STAGE), u.total * 256) != crc) finish(U_FLASH);
    replace_firmware(ofs, (uint32_t *)out);
}
