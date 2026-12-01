/* Waveshare ESP32-C5-Touch-LCD-2.8: the pins this firmware uses. Read from
 * Waveshare's board support package for this board
 * (github.com/waveshareteam/ESP32-C5-Touch-LCD-2.8) and tried on the board. */
#pragma once

/* One I2C bus for the expander and the touch chip. */
#define I2C_SDA 0
#define I2C_SCL 1
#define I2C_HZ 400000
#define EXPANDER_ADDR 0x24 /* a CH32V003 with Waveshare's firmware */
#define TOUCH_ADDR 0x58    /* CST3530 */
#define TOUCH_HZ 100000

/* The expander's pins that become outputs. */
#define EXIO_TOUCH_RST 0 /* low holds the touch chip in reset */
#define EXIO_LCD_RST 1   /* low holds the panel in reset */

/* The panel: ST7789, 240 x 320, on SPI2. */
#define LCD_SCLK 6
#define LCD_MOSI 7
#define LCD_DC 9
#define LCD_CS 10
#define TF_CS 23    /* the card slot shares the bus; its chip select is held high */
#define TOUCH_INT 5 /* low while the touch chip has a report */
