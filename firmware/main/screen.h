/* The one page: a state line, a row for each thing it can send, three
 * settings and STOP. The same places answer a finger and a "tap" over USB. */
#pragma once
#include <stdbool.h>
#include "tx.h"

typedef struct {
    int channel; /* 6 or 36 */
    bool high;   /* false: Wi-Fi 2 dBm, BLE -12 dBm. true: 10 dBm and 0 dBm */
    int seconds; /* one of SCREEN_SECONDS */
} screen_opts_t;

typedef enum { HIT_NONE = -1, HIT_MODE0 = 0, /* ... HIT_MODE0 + TX_MODES - 1 */ HIT_VIDEO = TX_MODES, HIT_CHANNEL = 100, HIT_POWER, HIT_SECONDS, HIT_STOP } screen_hit_t;

screen_hit_t screen_hit(int x, int y);
/* Next value of a setting, in its ring. */
void screen_next(screen_opts_t *o, screen_hit_t which);
/* Paint. head_only repaints the state line alone, for the countdown. */
void screen_paint(const tx_state_t *st, const screen_opts_t *o, bool screen_ok_touch, bool head_only);
