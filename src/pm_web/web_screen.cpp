/* The text screen and the keyboard of the PC, see web_screen.h */
#include <string.h>
#include "pico/time.h"
#include "pico/multicore.h"
#include "../pm_defines.h"
#include "../pm_gvars.h"
#include "../pm_debug.h"
#include "../pm_libs/pm_pccmd.h"
#include "../pm_libs/bus_irq.h"
#include "web_screen.h"

extern uint32_t PC_DB_Start;                         // Address of the disk buffer (DPRAM 1000h) for the PC
extern volatile uint8_t PM_Status;

#define DP_BIOS   0x1A00u                            // Free part of the DPRAM : BIOS variables, then the text
#define DP_TEXT   0x1B00u
#define CHUNK     512u                               // The interrupts of the PC wait during the copy : less than 1 ms
#define BIOS_VARS 0x90u
#define KEYS      64u
#define GAP_US    5000u                              // For the program of the PC, between two interrupts
#define FULL_US   40000u                             // The same if the keyboard buffer is full
#define PARAMS    10u                                // Bytes used by our commands

#if PM_WEB_PSRAM
#include "psram_cached.h"
static uint8_t *text = (uint8_t *)0;                // Only written and read by the web page : no need of fast memory
#else
static uint8_t text[SCREEN_MAX];
#endif
static uint8_t info[SCREEN_HEAD];                    // Number, answer, mode, columns, rows, cursor x, y, visible
static uint32_t size_now, pos;                       // Of the screen being copied
static uint16_t keys[KEYS];
static uint32_t k_head, k_tail;
static bool raised, answered;
static bool again;                                   // The last request was never taken : its signal can be lost, send a new one
static uint32_t raised_us, gone_us, next_us, want_ms, answer_ms;
static uint32_t served_us;                           // End of the last answer
static bool full;                                    // The keyboard buffer of the BIOS had no place for all keys
static uint32_t active_ms;                           // Last key or change of the screen : read more often

static uint32_t ms(void) { return to_ms_since_boot(get_absolute_time()); }
static bool wanted(void) { return want_ms && (int32_t)(ms() - want_ms) <= 3000; }        // Signed : "| 1" can be 1 ms in the future
static uint16_t w16(uint32_t o) { return (uint16_t)(PM_DP_RAM[DP_BIOS + o] | PM_DP_RAM[DP_BIOS + o + 1] << 8); }

// The PC can be reset at any time : no endless wait
static bool wait_state(uint8_t a, uint8_t b)
{
    const uint32_t t = time_us_32();
    for (;;) {
        const uint8_t s = PCCR_PCSTATE;
        if (s == a || s == b) return true;
        if (time_us_32() - t > 20000) return false;
    }
}

// The parameters are written when the previous command is finished
static bool ready(void)
{
    if (!wait_state(PCC_PCS_CMDEND, PCC_PCS_WAITCMD)) return false;
    if (PCCR_PCSTATE == PCC_PCS_CMDEND) {
        PCCR_PMSTATE = PCC_PMS_CMDACK;
        return wait_state(PCC_PCS_WAITCMD, PCC_PCS_WAITCMD);
    }
    return true;
}

static bool send(uint8_t cmd)
{
    PCCR_CMD = cmd;
    PCCR_PMSTATE = PCC_PMS_CMDSENT;
    const uint32_t t = time_us_32();
    while (PCCR_PCSTATE == PCC_PCS_WAITCMD) if (time_us_32() - t > 20000) return false;
    return true;
}

static void put_addr(uint32_t o, uint32_t a)         // Segment and offset
{
    PM_DP_RAM[OFFS_PCCMDPARAM + o] = a & 15;
    PM_DP_RAM[OFFS_PCCMDPARAM + o + 1] = 0;
    PM_DP_RAM[OFFS_PCCMDPARAM + o + 2] = (uint8_t)(a >> 4);
    PM_DP_RAM[OFFS_PCCMDPARAM + o + 3] = (uint8_t)(a >> 12);
}

static bool copy(uint32_t from, uint32_t dp, uint32_t bytes)
{
    if (!ready()) return false;
    put_addr(0, from);
    put_addr(4, PC_DB_Start - 0x1000 + dp);
    PM_DP_RAM[OFFS_PCCMDPARAM + 8] = (uint8_t)(bytes / 2);
    PM_DP_RAM[OFFS_PCCMDPARAM + 9] = (uint8_t)(bytes / 2 >> 8);
    return send(PCC_MemCopyW) && wait_state(PCC_PCS_CMDEND, PCC_PCS_CMDEND);
}

static bool write16(uint32_t a, uint16_t v)
{
    if (!ready()) return false;
    put_addr(0, a);
    PM_DP_RAM[OFFS_PCCMDPARAM + 4] = (uint8_t)v;
    PM_DP_RAM[OFFS_PCCMDPARAM + 5] = (uint8_t)(v >> 8);
    return send(PCC_MEMW16) && wait_state(PCC_PCS_CMDEND, PCC_PCS_CMDEND);
}

static bool end(void) { return ready() && send(PCC_EndCommand); }

// The keys go to the keyboard buffer of the BIOS. The interrupts of the PC are off : nobody else changes it
static bool type_keys(void)
{
    uint16_t head = w16(0x1A), tail = w16(0x1C), first = w16(0x80), last = w16(0x82);
    if (!first || !last) { first = 0x1E; last = 0x3E; }
    full = true;                                     // Also if the buffer can not be used now
    if (first >= last || last > 0x400 || (first | last | head | tail) & 1 || head < first || head >= last || tail < first || tail >= last) return true;
    const uint16_t before = tail;
    full = false;
    while (k_tail != k_head) {
        const uint16_t next = tail + 2 == last ? first : (uint16_t)(tail + 2);
        if (next == head) { full = true; break; }
        if (!write16(0x400u + tail, keys[k_tail % KEYS])) return false;
        k_tail++;
        tail = next;
        active_ms = ms();
    }
    return tail == before || write16(0x41C, tail);
}

static bool read_screen(void)
{
    if (!copy(0x400, DP_BIOS, BIOS_VARS)) return false;
    const uint8_t mode = PM_DP_RAM[DP_BIOS + 0x49] & 0x7F, page = PM_DP_RAM[DP_BIOS + 0x62] & 7;
    const uint32_t cols = w16(0x4A), start = w16(0x4E);
    uint32_t rows = PM_DP_RAM[DP_BIOS + 0x84] + 1u;
    if (rows < 25 || rows > 60) rows = 25;
#if PM_WEB_PSRAM
    if (!text) text = (uint8_t *)psc_calloc(1, SCREEN_MAX);
    if (!text) return false;
#endif
    const bool is_text = (mode <= 3 || mode == 7) && (cols == 40 || cols == 80) && cols * rows * 2 <= SCREEN_MAX;
    const uint32_t size = is_text ? cols * rows * 2 : 0;
    const uint8_t x = PM_DP_RAM[DP_BIOS + 0x50 + page * 2], y = PM_DP_RAM[DP_BIOS + 0x51 + page * 2];
    const bool cursor = !(PM_DP_RAM[DP_BIOS + 0x61] & 0x20);
    if (k_tail != k_head && !type_keys()) return false;
    if (size != size_now) { size_now = size; pos = 0; }
    if (size) {
        const uint32_t n = size - pos < CHUNK ? size - pos : CHUNK;
        if (!copy((mode == 7 ? 0xB0000u : 0xB8000u) + ((start + pos) & (mode == 7 ? 0xFFFu : 0x7FFFu)), DP_TEXT, n)) return false;
        for (uint32_t i = 0; i < n; i++) {
            const uint8_t c = PM_DP_RAM[DP_TEXT + i];
            if (text[pos + i] != c) { text[pos + i] = c; active_ms = ms(); }
        }
        pos += n;
    }
    if (pos >= size) {                               // Complete
        pos = 0;
        info[0]++;
        info[2] = mode; info[3] = (uint8_t)(size ? cols : 0); info[4] = (uint8_t)(size ? rows : 0);
        info[5] = x; info[6] = y; info[7] = cursor;
    }
    return true;
}

// The PC can be reading a text from the parameters area when we interrupt it (list of the disks at start) : give it back unchanged
static bool serve(void)
{
    uint8_t before[PARAMS];
    for (uint32_t i = 0; i < PARAMS; i++) before[i] = PM_DP_RAM[OFFS_PCCMDPARAM + i];
    const bool ok = read_screen();
    for (uint32_t i = 0; i < PARAMS; i++) PM_DP_RAM[OFFS_PCCMDPARAM + i] = before[i];
    __dmb();
    return ok && end();
}

static bool taken(void) { return BV_PCCMD_SOURCE == 2 && PCCR_PCSTATE == PCC_PCS_WAITCMD; }

void web_screen_command(void)
{
    if (!raised) return;
    // The PC can be in the interrupt, just before it waits for us : the time to go there from the test of the request
    SVAR_IRQ->IRR_list[IRQ_R_PCCMD] = 0;
    __dmb();
    const uint32_t t = time_us_32();
    while (time_us_32() - t < 300) if (taken()) { end(); break; }
    raised = false;
}

// What the interrupt was doing when a request was not taken for one second, for the problem report
web_screen_lost_t web_screen_lost;
static void lost_note(uint32_t now)
{
    web_screen_lost_t *l = &web_screen_lost;
    l->count++;
    if (again) return;                      // Same one : keep the first state
    l->requested = SVAR_IRQ->PM_IRR;
    l->service = SVAR_IRQ->PM_ISR;
    l->source = SVAR_IRQ->IRR_list[IRQ_R_PCCMD];
    l->ack_to_raise_us = (int32_t)(raised_us - (uint32_t)PM_IRQ_AckTime);
    l->sent_us = (int32_t)((uint32_t)PM_IRQ_SendTime - raised_us);
}

void web_screen_poll(void)
{
    const uint32_t now = time_us_32();
    if (raised) {
        if (taken()) {
            if (again) web_screen_lost.back++;
            answered = serve();
            raised = again = false;
            answer_ms = ms();
            served_us = time_us_32();
            next_us = served_us + (!answered ? 2000000 : pos ? 3000 : full ? FULL_US : ms() - active_ms < 2000 ? 30000 : 150000);
            gone_us = 0;
            return;
        }
        if (SVAR_IRQ->IRR_list[IRQ_R_PCCMD]) gone_us = 0;
        else if (!gone_us) gone_us = now | 1;
        else if ((int32_t)(now - gone_us) > 2000) { raised = false; next_us = now + 5000; return; }    // Refused : the PC uses the PC commands
        if (now - raised_us > 1000000) { lost_note(now); web_screen_command(); again = true; next_us = now + 100000; }    // The program does not take interrupts
        return;
    }
    // Taken after we stopped waiting for it : the PC must not wait for ever. A command of the PC is seen before its own wait
    if (taken() && PM_Status == STAT_READY && !multicore_fifo_rvalid()) { end(); return; }
    if (!wanted()) { k_tail = k_head; next_us = now; return; }      // Nobody looks at it. next_us : more than 35 minutes ago would be the future
    // New keys do not wait for the next look at the screen. But the PC always gets time between two interrupts : without it
    // its program can not empty the keyboard buffer, and the interrupts pile up ("Internal stack overflow" of MS-DOS)
    if ((int32_t)(now - next_us) < 0 && (k_tail == k_head || !answered || pos || full || now - served_us < GAP_US)) return;
    if (!BV_IRQ || PM_Status != STAT_READY || PCCR_PCSTATE != PCC_PCS_NOTREADY || multicore_fifo_rvalid()) return;
    BV_PCCMD_SOURCE = 0;
    __dmb();
    raised = true;
    raised_us = now;
    gone_us = 0;
    bus_pm_irq_raise(IRQ_R_PCCMD, 1, again);         // PM_IRR stays 1 after a lost signal : without "again", nothing is sent any more
}

uint32_t web_screen_head(uint8_t *h)
{
    if (!wanted()) { info[3] = info[4] = 0; answer_ms = 0; size_now = pos = 0; }   // Old screen
    want_ms = ms() | 1;
    info[1] = answer_ms && ms() - answer_ms < 2500;
    memcpy(h, info, SCREEN_HEAD);
    return info[3] * info[4] * 2u;
}

const uint8_t *web_screen_text(void) { return text; }

static int digit(char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1; }

bool web_screen_keys(const char *hex)
{
    const size_t n = strlen(hex);
    if (!n || n % 4 || n / 4 > KEYS - (k_head - k_tail)) return false;
    for (size_t i = 0; i < n; i++) if (digit(hex[i]) < 0) return false;
    for (size_t i = 0; i < n; i += 4, k_head++)
        keys[k_head % KEYS] = (uint16_t)(digit(hex[i]) << 12 | digit(hex[i + 1]) << 8 | digit(hex[i + 2]) << 4 | digit(hex[i + 3]));
    want_ms = ms() | 1;
    return true;
}
