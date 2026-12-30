// Sound Blaster test (PMSBTEST.COM) : Checks the bytes received by DMA against a known sequence
#pragma once
#include <stdint.h>
#include <stdbool.h>

enum { SBT_COUNT, SBT_WRONG, SBT_SLIPS, SBT_TC, SBT_LATE, SBT_WAIT_US, SBT_FULL, SBT_EMPTY,
       SBT_IRQ, SBT_ACK_US, SBT_I2S, SBT_EXTRA, SBT_WORDS };
#define SBT_ERRORS 32

typedef struct {
    volatile bool     active, mute;
    volatile uint32_t v[SBT_WORDS];
    uint32_t          i2s_start, irq_time;
    volatile bool     irq_wait;
    bool              synced;
    uint8_t           expected, misses;
    volatile uint32_t errors;
    struct { uint32_t index; uint8_t expected, got; } err[SBT_ERRORS];
} sb_test_t;

extern volatile bool sb_old_playback;      // True: No smoothing and no limit, as before

// The next byte of the sequence depends only of the previous one, and all the 256 values are used
static inline uint8_t sbt_next(uint8_t b) { return (uint8_t)(b * 5 + 17); }

// Recorder : The samples and the DSP commands received from a game
#define SBR_CMDS 600
typedef struct { uint32_t us; uint32_t total; uint8_t port, value; } sb_cmd_t;
typedef struct {
    volatile bool     on;
    uint8_t          *data;
    volatile uint32_t size, count, total, irqs, late, ncmd, extra;
    uint32_t          quiet, start_us;
    sb_cmd_t         *cmd;                  // SBR_CMDS, only when it was used
} sb_rec_t;

static inline void sbr_byte(sb_rec_t *r, uint8_t b)
{
    r->total = r->total + 1;
    if (b >= 126 && b <= 130) { if (r->quiet < 5000) r->quiet++; } else r->quiet = 0;
    if (r->quiet >= 4000) return;          // Long silences are not recorded
    uint32_t n = r->count;
    if (n < r->size) { r->data[n] = b; r->count = n + 1; }
}

static inline void sbr_cmd(sb_rec_t *r, uint32_t us, uint8_t port, uint8_t value)
{
    uint32_t n = r->ncmd;
    if (n < SBR_CMDS) { r->cmd[n].us = us - r->start_us; r->cmd[n].total = r->total; r->cmd[n].port = port; r->cmd[n].value = value; }
    r->ncmd = n + 1;
}

static inline void sbt_byte(sb_test_t *t, uint8_t b, bool tc)
{
    uint32_t n = t->v[SBT_COUNT];
    t->v[SBT_COUNT] = n + 1;
    if (tc) t->v[SBT_TC] = t->v[SBT_TC] + 1;
    if (!t->synced) { t->synced = true; t->misses = 0; t->expected = sbt_next(b); return; }
    if (b == t->expected) { t->misses = 0; t->expected = sbt_next(b); return; }
    uint32_t e = t->errors;
    if (e < SBT_ERRORS) { t->err[e].index = n; t->err[e].expected = t->expected; t->err[e].got = b; }
    t->errors = e + 1;
    t->v[SBT_WRONG] = t->v[SBT_WRONG] + 1;
    if (++t->misses >= 3) {                // Not one bad byte : The sequence has moved, follow it
        t->v[SBT_SLIPS] = t->v[SBT_SLIPS] + 1;
        t->misses = 0;
        t->expected = sbt_next(b);
    } else t->expected = sbt_next(t->expected);
}
