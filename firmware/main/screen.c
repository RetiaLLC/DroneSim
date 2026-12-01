/* See screen.h. Painted in bands of 16 rows into one small buffer. */
#include <stdio.h>
#include <string.h>
#include "panel.h"
#include "screen.h"
#include "fonts.h" /* Terminus, OFL-1.1: LICENSE-fonts.txt */

#define BAND 16
#define HEAD_H 48
#define ROW_Y 48
#define ROW_H 26
#define ROWS (TX_MODES + 1) /* the last row is the analog video */
#define OPT_Y (ROW_Y + ROWS * ROW_H) /* 256 */
#define OPT_H 32
#define STOP_Y (OPT_Y + OPT_H) /* 288 */

#define RGB(r, g, b) ((uint16_t)(((r) >> 3) << 11 | ((g) >> 2) << 5 | (b) >> 3))
#define C_BG RGB(10, 12, 16)
#define C_ROW RGB(26, 30, 38)
#define C_LINE RGB(60, 66, 78)
#define C_TEXT RGB(230, 232, 236)
#define C_DIM RGB(140, 146, 158)
#define C_ON RGB(200, 40, 30)
#define C_OK RGB(60, 190, 110)

static const char *const LABELS[ROWS] = {"RID Wi-Fi beacon", "RID Wi-Fi NAN", "RID BLE legacy",   "RID BLE extended",
                                         "RID BLE coded",    "French ID",     "Wi-Fi link (lab)", "Analog video 5.8"};
static const int SECONDS[] = {10, 20, 60, 120};

static uint8_t buf[PANEL_W * BAND * 2];
static int band_y;

static void fill(int x, int y, int w, int h, uint16_t c) {
    int top = y < band_y ? band_y : y, bottom = y + h > band_y + BAND ? band_y + BAND : y + h;
    int left = x < 0 ? 0 : x, right = x + w > PANEL_W ? PANEL_W : x + w;
    for (int yy = top; yy < bottom; yy++)
        for (int xx = left; xx < right; xx++) {
            uint8_t *p = buf + ((yy - band_y) * PANEL_W + xx) * 2;
            p[0] = (uint8_t)(c >> 8);
            p[1] = (uint8_t)c;
        }
}
static void text(const ui_font_t *f, int x, int y, uint16_t c, const char *s) {
    if (y >= band_y + BAND || y + f->h <= band_y) return;
    for (; *s; s++, x += f->w) {
        int ch = (unsigned char)*s;
        if (ch < 32 || ch > 126) ch = '?';
        const uint8_t *g = f->glyphs + (ch - 32) * f->h * f->bpr;
        for (int gy = 0; gy < f->h; gy++)
            for (int gx = 0; gx < f->w; gx++)
                if (g[gy * f->bpr + gx / 8] & (0x80 >> (gx % 8))) fill(x + gx, y + gy, 1, 1, c);
    }
}
static void centred(const ui_font_t *f, int x, int w, int y, uint16_t c, const char *s) {
    text(f, x + (w - (int)strlen(s) * f->w) / 2, y, c, s);
}

screen_hit_t screen_hit(int x, int y) {
    if (x < 0 || x >= PANEL_W || y < ROW_Y || y >= PANEL_H) return HIT_NONE;
    if (y < OPT_Y) return (screen_hit_t)(HIT_MODE0 + (y - ROW_Y) / ROW_H);
    if (y < STOP_Y) return x < 80 ? HIT_CHANNEL : x < 160 ? HIT_POWER : HIT_SECONDS;
    return HIT_STOP;
}

void screen_next(screen_opts_t *o, screen_hit_t which) {
    if (which == HIT_CHANNEL) o->channel = o->channel == 6 ? 36 : 6;
    if (which == HIT_POWER) o->high = !o->high;
    if (which == HIT_SECONDS) {
        int n = sizeof(SECONDS) / sizeof(SECONDS[0]), i = 0;
        while (i < n && SECONDS[i] != o->seconds) i++;
        o->seconds = SECONDS[(i + 1) % n];
    }
}

static void paint_band(const tx_state_t *st, const screen_opts_t *o, bool touch) {
    bool on = strcmp(st->mode, "idle") != 0;
    char s[40];
    fill(0, band_y, PANEL_W, BAND, C_BG);
    /* The state line. */
    text(&FONT_SMALL, 8, 4, C_DIM, touch ? "DRONESIM  TEST SIGNALS" : "DRONESIM  NO TOUCH");
    if (!st->ready) {
        text(&FONT_BIG20, 8, 20, C_ON, "RADIO FAULT");
    } else if (on) {
        unsigned left = (tx_remaining_ms() + 999) / 1000;
        if (!strcmp(st->mode, TX_VIDEO_MODE)) snprintf(s, sizeof(s), "VIDEO  %3u s run", left); /* painted once: no countdown */
        else snprintf(s, sizeof(s), "SENDING %3u s", left);
        fill(0, 18, PANEL_W, 26, C_ON);
        text(&FONT_BIG20, 8, 21, C_TEXT, s);
    } else {
        text(&FONT_BIG20, 8, 20, C_OK, "IDLE");
        text(&FONT_SMALL, 70, 27, C_DIM, "nothing on the air");
    }
    /* What it can send. */
    for (int i = 0; i < ROWS; i++) {
        int y = ROW_Y + i * ROW_H;
        bool mine = on && !strcmp(st->mode, i < TX_MODES ? TX_MODE_NAMES[i] : TX_VIDEO_MODE);
        fill(2, y + 1, PANEL_W - 4, ROW_H - 2, mine ? C_ON : C_ROW);
        text(&FONT_LABEL, 12, y + 5, C_TEXT, LABELS[i]);
        if (mine) {
            if (!strncmp(st->mode, "ble_", 4)) snprintf(s, sizeof(s), "BLE");
            else if (i == TX_MODES) snprintf(s, sizeof(s), "%d", st->channel);
            else snprintf(s, sizeof(s), "ch %d", st->channel);
            text(&FONT_LABEL, PANEL_W - 12 - (int)strlen(s) * 8, y + 5, C_TEXT, s);
        }
    }
    /* The settings for the next start. */
    snprintf(s, sizeof(s), "CH %d", o->channel);
    fill(2, OPT_Y + 1, 76, OPT_H - 2, C_LINE);
    centred(&FONT_LABEL, 2, 76, OPT_Y + 8, C_TEXT, s);
    fill(82, OPT_Y + 1, 76, OPT_H - 2, C_LINE);
    centred(&FONT_LABEL, 82, 76, OPT_Y + 8, C_TEXT, o->high ? "HIGH" : "LOW");
    snprintf(s, sizeof(s), "%d s", o->seconds);
    fill(162, OPT_Y + 1, 76, OPT_H - 2, C_LINE);
    centred(&FONT_LABEL, 162, 76, OPT_Y + 8, C_TEXT, s);
    /* STOP. */
    fill(2, STOP_Y + 1, PANEL_W - 4, PANEL_H - STOP_Y - 2, on ? C_ON : C_ROW);
    centred(&FONT_BIG20, 0, PANEL_W, STOP_Y + 6, on ? C_TEXT : C_DIM, "STOP");
}

void screen_paint(const tx_state_t *st, const screen_opts_t *o, bool touch, bool head_only) {
    for (band_y = 0; band_y < (head_only ? HEAD_H : PANEL_H); band_y += BAND) {
        paint_band(st, o, touch);
        panel_send(band_y, BAND, buf);
    }
}
