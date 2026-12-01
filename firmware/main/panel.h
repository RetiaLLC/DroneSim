/* The screen and touch: the ST7789 and the CST3530 of the Waveshare
 * ESP32-C5-Touch-LCD-2.8, upright (240 wide, 320 high, USB-C at the foot). */
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

#define PANEL_W 240
#define PANEL_H 320
esp_err_t panel_init(void);
bool panel_touch_ok(void);
/* Rows y to y + rows of the screen; two bytes a pixel, high byte first. Returns when they are sent. */
void panel_send(int y, int rows, const uint8_t *pixels);
void panel_backlight(uint8_t percent);
/* True while the touch chip has something to say: one pin read, no bus traffic. */
bool panel_touch_waiting(void);
/* True if a finger is on the glass, with its place. */
bool panel_touch_read(int *x, int *y);
