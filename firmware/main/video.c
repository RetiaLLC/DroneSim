/* SPDX-License-Identifier: 0BSD */
/* See video.h.
 *
 * How the carrier is made is the method of esp32-sdr-trx's ESP32-C5 port
 * (github.com/sjunger/esp32-sdr-trx, firmware-c5/src/radio.c, 0BSD): the
 * vendor's test tone switches the transmit chain on at a frequency, stopping
 * the tone hands the DAC to the "TX DC" register, and the CPU writes I and Q
 * into that register. Read there on 1 Dec 2026; the register, its bits, the
 * two calls and the weakest tone setting are theirs. That project writes
 * 480 000 samples a second for voice. Here the loop is as short as it can
 * be, because video needs megahertz.
 *
 * The signal is 625-line video as a camera sends it: 64 us a line, two
 * interlaced fields of 312.5 lines, five equalising pulses, five broad
 * pulses and five equalising pulses around each field's start, all on a grid
 * of half lines. A line is a sync pulse of 4.7 us, 5.7 us of blank, 52 us of
 * picture and the rest blank. The level sets the frequency: sync tip lowest,
 * white highest, the LO in the middle. The picture's 144 rows go out on four
 * lines each, two in either field.
 *
 * The line grid never moves: every line and half line starts at its own
 * time, counted from the first, and a part that began late is cut short.
 * Interrupts are off except in two blank lines after each field sync.
 */
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_attr.h"
#include "esp_cpu.h"
#include "esp_phy_cert_test.h"
#include "esp_private/esp_clk.h"
#include "esp_timer.h"
#include "fonts.h"
#include "video.h"
#if __has_include("picture_local.h")
#include "picture_local.h" /* a picture made by tools/picture.py, not in git */
#define HAVE_LOCAL_PICTURE 1
#endif

void phy_stop_tx_tone(unsigned int enable); /* libphy.a */

#define TXDC_REG (*(volatile uint32_t *)0x600A0C08u) /* I 9:0, Q 19:10; bit 26 puts them on the DAC */
#define TXDC_IQ_MASK 0xFFFFFu
#define TXDC_INJECT (1u << 26)
/* Quarter dB below full for the test tone, the weakest setting the source project used. Asking for 20 dB
 * instead of 30 changed nothing at a receiver (measured on 1 Dec 2026): what sets the level of the samples
 * written here is not known. */
#define TONE_BACKOFF 120u
#define AMPLITUDE 240     /* DAC counts; the path is linear to about 250 (read: the same source) */

#define LINES 625
#define PIC1_FIRST 22  /* field 1: picture on lines 22 to 309 (counted from 0) */
#define PIC2_FIRST 335 /* field 2: lines 335 to 621 */
#define PIC_LINES 288
#define LVL_BLANK 77  /* 0.3 of the way from sync tip (0) to white (255) */
#define LVL_MID 128   /* the level that is the LO itself */
#define PHASE_BITS 10

static uint8_t *picture;
static uint8_t lvl_sync = 0, lvl_blank = LVL_BLANK; /* in RAM, not in flash: read with the cache off limits */
enum { H_LINE, H_BROAD, H_EQ, H_BLANK };                 /* what a half line begins with */
static uint8_t half_a[LINES], half_b[LINES];           /* for each line, its two halves */
static int16_t row_of[LINES];                           /* the picture row a line carries, or -1 */
static uint8_t window[LINES];                           /* 1: interrupts are let in on this line */
static uint32_t inctab[256];
static uint32_t wordtab[1u << PHASE_BITS];

typedef struct {
    uint32_t line_cycles, half_cycles, broad_cycles, hold_cycles, n_sync, n_eq, n_bp, n_act, step;
} plan_t;

uint8_t *video_picture(void) { return picture; }

bool video_init(void) {
    picture = malloc(VIDEO_W * VIDEO_H);
    if (!picture) return false;
    video_test_card();
    return true;
}

static void card_text(const ui_font_t *f, int x, int y, int sx, int sy, uint8_t level, const char *s) {
    for (; *s; s++, x += f->w * sx) {
        const uint8_t *g = f->glyphs + ((unsigned char)*s - 32) * f->h * f->bpr;
        for (int gy = 0; gy < f->h; gy++)
            for (int gx = 0; gx < f->w; gx++)
                if (g[gy * f->bpr + gx / 8] & (0x80 >> (gx % 8)))
                    for (int j = 0; j < sy; j++)
                        for (int i = 0; i < sx; i++) {
                            int px = x + gx * sx + i, py = y + gy * sy + j;
                            if (px >= 0 && px < VIDEO_W && py >= 0 && py < VIDEO_H) picture[py * VIDEO_W + px] = level;
                        }
    }
}

/* The picture's bytes, 0 black to 255 white, become levels: black is the
 * blank level and nothing in a picture reaches down to the sync tip. */
void video_levels(void) {
    for (int i = 0; i < VIDEO_W * VIDEO_H; i++) picture[i] = (uint8_t)(LVL_BLANK + picture[i] * (255 - LVL_BLANK) / 255);
}

/* The picture from tools/picture.py if the build has one. Otherwise eight grey bars over a black band that says what this is. */
void video_test_card(void) {
#ifdef HAVE_LOCAL_PICTURE
    memcpy(picture, PICTURE_LOCAL, VIDEO_W * VIDEO_H);
    video_levels();
    return;
#endif
    for (int y = 0; y < VIDEO_H; y++)
        for (int x = 0; x < VIDEO_W; x++) picture[y * VIDEO_W + x] = y < 84 ? (uint8_t)((7 - x / 30) * 255 / 7) : 0;
    card_text(&FONT_LABEL, 56, 90, 2, 1, 255, "DRONESIM");
    card_text(&FONT_LABEL, 20, 112, 1, 1, 200, "SYNTHETIC VIDEO  LAB USE");
    for (int x = 0; x < VIDEO_W; x++) picture[(VIDEO_H - 6) * VIDEO_W + x] = (uint8_t)(x * 255 / (VIDEO_W - 1)); /* a ramp */
    video_levels();
}

/* n samples: the level at src, walked in steps of step / 65536 bytes (0 holds one level). */
/* Optimised whatever the build's setting is: every instruction here is 4 ns of every sample. */
static uint32_t IRAM_ATTR __attribute__((noinline, optimize("O2"))) emit(const uint8_t *src, uint32_t step, uint32_t n, uint32_t phase) {
    const uint32_t *inc = inctab, *words = wordtab;
    uint32_t pos = 0;
    do {
        phase += inc[src[pos >> 16]];
        TXDC_REG = words[phase >> (32 - PHASE_BITS)];
        pos += step;
    } while (--n);
    return phase;
}

static void tables(uint32_t upper, uint32_t cycles_x16, unsigned dev_khz) {
    for (unsigned k = 0; k < (1u << PHASE_BITS); k++) {
        double a = 2.0 * M_PI * k / (1u << PHASE_BITS);
        int32_t i = (int32_t)lround(AMPLITUDE * cos(a)), q = (int32_t)lround(AMPLITUDE * sin(a));
        wordtab[k] = upper | ((uint32_t)i & 0x3FFu) | (((uint32_t)q & 0x3FFu) << 10);
    }
    double dac_hz = (double)esp_clk_cpu_freq() * 16.0 / cycles_x16;
    for (int c = 0; c < 256; c++) {
        double hz = (c - LVL_MID) * (dev_khz * 1000.0) / 255.0;
        /* Measured on a receiver on 1 Dec 2026: a rising phase here is a falling frequency on the air. */
        inctab[c] = (uint32_t)(int32_t)llround(-hz / dac_hz * 4294967296.0);
    }
}

/* Cycles for one sample, times 16: the loop itself, timed over 8192 samples with interrupts off. */
static uint32_t IRAM_ATTR measure(void) {
    unsigned old = portSET_INTERRUPT_MASK_FROM_ISR();
    uint32_t t = esp_cpu_get_cycle_count();
    emit(&lvl_blank, 0, 8192, 0);
    t = esp_cpu_get_cycle_count() - t;
    portCLEAR_INTERRUPT_MASK_FROM_ISR(old);
    return t / 512; /* x 16 / 8192 */
}

static void make_plan(plan_t *p, uint32_t k16) {
    const uint32_t per_us = (uint32_t)(esp_clk_cpu_freq() / 1000000);
#define SAMPLES(cycles) ((uint32_t)(((uint64_t)(cycles) * 16) / k16))
    p->line_cycles = 64 * per_us;
    p->half_cycles = 32 * per_us;
    p->broad_cycles = 273 * per_us / 10;
    p->hold_cycles = 4 * k16 / 16 + 140; /* four samples, the calls and the look at the clock: 40 was too few (measured) */
    p->n_sync = SAMPLES(47 * per_us / 10);
    p->n_eq = SAMPLES(235 * per_us / 100);
    p->n_bp = SAMPLES(57 * per_us / 10);
    p->n_act = SAMPLES(52 * per_us);
    p->step = (VIDEO_W << 16) / p->n_act;
#undef SAMPLES
    /* The frame, line by line. Field sync 1 is lines 0 to 4, field sync 2 lines 310 to 317. */
    for (int l = 0; l < LINES; l++) {
        half_a[l] = half_b[l] = H_LINE;
        row_of[l] = -1;
        window[l] = l == 6 || l == 7 || l == 319 || l == 320;
        if (l >= PIC1_FIRST && l < PIC1_FIRST + PIC_LINES) row_of[l] = (int16_t)((l - PIC1_FIRST) / 2);
        if (l >= PIC2_FIRST && l < PIC2_FIRST + PIC_LINES - 1) row_of[l] = (int16_t)((l - PIC2_FIRST) / 2);
    }
    static const struct { uint16_t line; uint8_t a, b; } sync[] = {
        {0, H_BROAD, H_BROAD}, {1, H_BROAD, H_BROAD}, {2, H_BROAD, H_EQ},    {3, H_EQ, H_EQ},       {4, H_EQ, H_EQ},
        {310, H_EQ, H_EQ},     {311, H_EQ, H_EQ},     {312, H_EQ, H_BROAD},  {313, H_BROAD, H_BROAD}, {314, H_BROAD, H_BROAD},
        {315, H_EQ, H_EQ},     {316, H_EQ, H_EQ},     {317, H_EQ, H_BLANK},  {622, H_LINE, H_EQ},   {623, H_EQ, H_EQ},
        {624, H_EQ, H_EQ}};
    for (unsigned i = 0; i < sizeof(sync) / sizeof(sync[0]); i++) {
        half_a[sync[i].line] = sync[i].a;
        half_b[sync[i].line] = sync[i].b;
    }
}

static inline void IRAM_ATTR wait_for(uint32_t when) {
    while ((int32_t)(esp_cpu_get_cycle_count() - when) < 0) {}
}

/* One level until shortly before a time, four samples at a go. */
static uint32_t IRAM_ATTR hold(const plan_t *p, const uint8_t *level, uint32_t until, uint32_t phase) {
    while ((int32_t)(until - esp_cpu_get_cycle_count()) > (int32_t)p->hold_cycles) phase = emit(level, 0, 4, phase);
    return phase;
}

/* A half line that is part of a field sync, from its start at `from`. */
static uint32_t IRAM_ATTR half(const plan_t *p, unsigned kind, uint32_t from, uint32_t phase) {
    if (kind == H_BROAD) phase = hold(p, &lvl_sync, from + p->broad_cycles, phase);
    else if (kind == H_EQ) phase = emit(&lvl_sync, 0, p->n_eq, phase);
    return hold(p, &lvl_blank, from + p->half_cycles, phase);
}

/* Frames until stop() or the count is reached (0: no count). */
static void IRAM_ATTR fields(const plan_t *p, unsigned count, bool (*stop)(void), video_info_t *out) {
    uint32_t phase = 0, slips = 0, done = 0, late_max = 0;
    static uint8_t was_late[LINES];
    memset(was_late, 0, sizeof(was_late));
    bool ended = false;
    int64_t began = esp_timer_get_time();
    uint32_t start = esp_cpu_get_cycle_count() + p->line_cycles;
    unsigned old = portSET_INTERRUPT_MASK_FROM_ISR();
    while (!ended) {
        for (int l = 0; l < LINES; l++, start += p->line_cycles) {
            int32_t late = (int32_t)(esp_cpu_get_cycle_count() - start);
            if (late > 0) {
                slips++;
                was_late[l] = 1;
                if ((uint32_t)late > late_max) late_max = (uint32_t)late;
            }
            if (late > (int32_t)p->line_cycles) continue; /* a whole line or more was lost: leave it out */
            wait_for(start);
            if (half_a[l] != H_LINE) {
                phase = half(p, half_a[l], start, phase);
                wait_for(start + p->half_cycles);
                phase = half(p, half_b[l], start + p->half_cycles, phase);
                continue;
            }
            phase = emit(&lvl_sync, 0, p->n_sync, phase);
            if (half_b[l] != H_LINE) { /* a line whose second half belongs to the field sync */
                phase = hold(p, &lvl_blank, start + p->half_cycles, phase);
                wait_for(start + p->half_cycles);
                phase = half(p, half_b[l], start + p->half_cycles, phase);
            } else if (row_of[l] >= 0) {
                phase = emit(&lvl_blank, 0, p->n_bp, phase);
                phase = emit(picture + row_of[l] * VIDEO_W, p->step, p->n_act, phase);
                phase = hold(p, &lvl_blank, start + p->line_cycles, phase);
            } else if (window[l]) {
                portCLEAR_INTERRUPT_MASK_FROM_ISR(old); /* whatever was waiting runs now */
                /* Asking takes up to 80 us (measured), which costs the line after: once in four frames is enough. */
                if (l == 6 && (done & 3) == 0 && stop && stop()) ended = true;
                /* Interrupts are let in for the first 40 us of the line only. One that came at the
                 * line's end made the next line start up to 2 us late (measured, 1 Dec 2026). */
                phase = hold(p, &lvl_blank, start + p->line_cycles * 5 / 8, phase);
                old = portSET_INTERRUPT_MASK_FROM_ISR();
                if (ended) break;
                phase = hold(p, &lvl_blank, start + p->line_cycles, phase);
            } else {
                phase = hold(p, &lvl_blank, start + p->line_cycles, phase);
            }
        }
        done++;
        if (count && done >= count) ended = true;
    }
    portCLEAR_INTERRUPT_MASK_FROM_ISR(old);
    out->fields = done * 2;
    out->slips = slips;
    out->late_max_ns = (uint32_t)((uint64_t)late_max * 1000 / (esp_clk_cpu_freq() / 1000000));
    for (int l = 0, n = 0; l < LINES && n < 8; l++)
        if (was_late[l]) out->late_lines[n++] = (uint16_t)(l + 1);
    out->field_us = (uint32_t)((esp_timer_get_time() - began) / (done * 2));
}

static void prepare(plan_t *p, uint32_t upper, unsigned dev_khz, video_info_t *out) {
    memset(out, 0, sizeof(*out));
    tables(upper, 16 * 16, dev_khz); /* any tables will do for the timing */
    uint32_t k16 = measure();
    tables(upper, k16, dev_khz);
    make_plan(p, k16);
    out->cycles_x16 = k16;
    out->dac_hz = (uint32_t)((uint64_t)esp_clk_cpu_freq() * 16 / k16);
    out->active = p->n_act;
    out->line_samples = (uint32_t)(((uint64_t)p->line_cycles * 16) / k16);
}

void video_bench(unsigned count, video_info_t *out) {
    const uint32_t orig = TXDC_REG;
    plan_t p;
    prepare(&p, orig & ~(TXDC_IQ_MASK | TXDC_INJECT), VIDEO_DEV_KHZ_DEFAULT, out); /* never on the DAC */
    fields(&p, count ? (count + 1) / 2 : 1, NULL, out);
    TXDC_REG = orig;
}

void video_run(unsigned mhz, unsigned dev_khz, bool (*stop)(void), video_info_t *out) {
    const uint32_t orig = TXDC_REG;
    plan_t p;
    /* The timing is taken before anything is on the air, with the DAC's input still switched away. */
    prepare(&p, orig & ~(TXDC_IQ_MASK | TXDC_INJECT), dev_khz, out);
    tables((orig & ~TXDC_IQ_MASK) | TXDC_INJECT, out->cycles_x16, dev_khz);
    TXDC_REG = orig;
    esp_phy_wifi_tx_tone(1, mhz, TONE_BACKOFF); /* the transmit chain on at mhz: a plain carrier */
    phy_stop_tx_tone(1);                        /* the tone off: the DAC takes the register */
    /* In the two lines where interrupts are let in, another task must not take the
     * processor: one did, for 46 ms, once in three runs of 45 s (measured). So this
     * task is the most urgent one for as long as the picture is sent. */
    const UBaseType_t priority = uxTaskPriorityGet(NULL);
    vTaskPrioritySet(NULL, configMAX_PRIORITIES - 1);
    fields(&p, 0, stop, out);
    vTaskPrioritySet(NULL, priority);
    TXDC_REG = orig;
    esp_phy_wifi_tx_tone(0, mhz, TONE_BACKOFF);
}
