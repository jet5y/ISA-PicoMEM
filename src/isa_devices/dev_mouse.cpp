#include "pico/stdlib.h"
#include "pico/time.h"       // time_us_64()
#include "hardware/sync.h"
#include "dev_mouse.h"
#include "../pm_defines.h"
#include "../pm_gvars.h"     // PM_DP_RAM
#include "../pm_debug.h"     // PM_INFO (diagnostic)

volatile pm_mouse_t pm_mouse;

// --- Movements waiting for the PC ------------------------------------------
// One entry for each state of the buttons : A click shorter than the time the PC needs is still seen
#define MOUSE_Q 8
static struct { int16_t x, y, w; uint8_t b; } mq[MOUSE_Q];
static uint8_t mq_first = 0, mq_nb = 0;
static uint8_t mq_last_b = 0;                    // Buttons of the last movement given to the PC

static int16_t mouse_sum(int a, int b) {
    a += b;
    return (int16_t)(a > 2000 ? 2000 : a < -2000 ? -2000 : a);
}

void pm_mouse_add(int dx, int dy, int wheel, uint8_t buttons) {
    buttons &= 0x07;                             // The other bits are for the wheel
    uint32_t s = save_and_disable_interrupts();
    uint8_t last = (uint8_t)((mq_first + mq_nb - 1) % MOUSE_Q);
    if (!mq_nb || (mq[last].b != buttons && mq_nb < MOUSE_Q)) {
        last = (uint8_t)((mq_first + mq_nb) % MOUSE_Q);
        mq[last].x = mq[last].y = mq[last].w = 0;
        mq_nb++;
    }
    mq[last].x = mouse_sum(mq[last].x, dx);
    mq[last].y = mouse_sum(mq[last].y, dy);
    mq[last].w = mouse_sum(mq[last].w, -wheel);
    mq[last].b = buttons;
    restore_interrupts(s);
}

bool pm_mouse_take(int8_t *dx, int8_t *dy, uint8_t *buttons) {
    bool ok = false;
    uint32_t s = save_and_disable_interrupts();
    while (mq_nb && !ok) {
        int x = mq[mq_first].x, y = mq[mq_first].y, w = mq[mq_first].w;
        x = x > 127 ? 127 : x < -127 ? -127 : x;
        y = y > 127 ? 127 : y < -127 ? -127 : y;
        w = w > 7 ? 7 : w < -7 ? -7 : w;
        *dx = (int8_t)x; *dy = (int8_t)y; *buttons = (uint8_t)(mq[mq_first].b | (w & 0x0F) << 4);   // An old PMMOUSE ignores the wheel
        ok = x || y || w || mq[mq_first].b != mq_last_b;   // Else nothing to say to the PC
        mq_last_b = mq[mq_first].b;
        mq[mq_first].x -= x; mq[mq_first].y -= y; mq[mq_first].w -= w;
        if (!mq[mq_first].x && !mq[mq_first].y && !mq[mq_first].w) { mq_first = (uint8_t)((mq_first + 1) % MOUSE_Q); mq_nb--; }
    }
    restore_interrupts(s);
    return ok;
}

void pm_mouse_clear(void) {
    uint32_t s = save_and_disable_interrupts();
    mq_nb = 0;
    mq_last_b = 0;
    restore_interrupts(s);
}

// --- USB mouse -> PS/2 aux packet builder ---------------------------------
// A USB mouse streams reports faster than PMBIOS drains the mailbox (18.2 Hz),
// so we ACCUMULATE deltas here and coalesce them into one standard 3-byte PS/2
// packet per drain. Movement is never dropped: a delta larger than one packet
// can carry is clamped and the remainder is kept for the next packet.
static int     s_ps2_acc_x   = 0;
static int     s_ps2_acc_y   = 0;
static uint8_t s_ps2_btn     = 0;
static uint8_t s_ps2_btn_last = 0xFF;   // force the first packet to publish buttons

void pm_mouse_ps2_accumulate(int dx, int dy, uint8_t jp_buttons) {
    s_ps2_acc_x += dx;
    s_ps2_acc_y += dy;
    // Map JP_BUTTON_* (held in pm_mouse.buttons) to PS/2 L/R/M (bits 0/1/2).
    // Middle (JP_BUTTON_S2 = bit 9) is truncated by the uint8 pm_mouse.buttons
    // pipeline, so only L/R survive today -- see dev_mouse.h. (TODO: widen the
    // pipeline for the middle button.)
    uint8_t b = 0;
    if (jp_buttons & 0x01) b |= 0x01;   // JP_B1 -> left
    if (jp_buttons & 0x02) b |= 0x02;   // JP_B2 -> right
    s_ps2_btn = b;
}

// Publish one coalesced PS/2 packet into the DPRAM mailbox when the previous
// one has been consumed (Rdy==0) and there is pending movement or a button
// change. Called every Core 0 loop iteration.
void pm_mouse_ps2_tick(void) {
    if (BV_USBMouse_Rdy) return;                       // PMBIOS not done yet
    bool moved       = (s_ps2_acc_x != 0) || (s_ps2_acc_y != 0);
    bool btn_changed = (s_ps2_btn != s_ps2_btn_last);
    if (!moved && !btn_changed) return;

    // Clamp to the signed 8-bit range a packet carries; keep the remainder.
    int dx = s_ps2_acc_x;
    int dy = s_ps2_acc_y;
    if (dx >  127) dx =  127; else if (dx < -127) dx = -127;
    if (dy >  127) dy =  127; else if (dy < -127) dy = -127;
    s_ps2_acc_x -= dx;
    s_ps2_acc_y -= dy;

    // PS/2 mouse Y is positive-UP; USB/screen Y is positive-DOWN -> negate.
    int py = -dy;

    uint8_t b0 = 0x08 | (s_ps2_btn & 0x07);            // bit3 always 1
    if (dx < 0) b0 |= 0x10;                            // X sign
    if (py < 0) b0 |= 0x20;                            // Y sign
    BV_USBMouse_B0 = b0;
    BV_USBMouse_B1 = (uint8_t)(dx & 0xFF);
    BV_USBMouse_B2 = (uint8_t)(py & 0xFF);
    BV_USBMouse_Rdy = 1;                               // publish for PMBIOS

    s_ps2_btn_last = s_ps2_btn;
}
