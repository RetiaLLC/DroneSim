/* See panel.h. The pins are in board.h.
 *
 * The expander is a CH32V003 running Waveshare's firmware, at 0x24:
 *   0x02 direction, a bit per pin, 1 is output      0x03 output levels
 *   0x05 backlight PWM, 0 to 255
 * The touch chip takes four command bytes and answers with a report:
 *   D0 03 00 00  what it is: bytes 2 and 3 are CA CA
 *   D0 07 00 00  the fingers: 32 bytes, see panel_touch_read
 *   D0 00 02 AB  "report taken"
 * These facts are read from Waveshare's board support package and its driver
 * for the touch chip (esp_lcd_touch_cst3530, Apache-2.0); nothing of that
 * driver is copied here. */
#include <string.h>
#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "driver/spi_master.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_vendor.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "board.h"
#include "panel.h"

enum { EXIO_DIR = 0x02, EXIO_OUT = 0x03, EXIO_PWM = 0x05 };
#define LCD_HZ 40000000

static i2c_master_dev_handle_t expander, touch;
static esp_lcd_panel_handle_t lcd;
static SemaphoreHandle_t sent;
static uint8_t exio_out;
static bool touch_ok;

bool panel_touch_ok(void) { return touch_ok; }

static esp_err_t exio_write(uint8_t reg, uint8_t value) {
    const uint8_t bytes[2] = {reg, value};
    return i2c_master_transmit(expander, bytes, sizeof(bytes), 100);
}
static esp_err_t exio_pin(int pin, bool high) {
    exio_out = high ? (uint8_t)(exio_out | 1u << pin) : (uint8_t)(exio_out & ~(1u << pin));
    return exio_write(EXIO_OUT, exio_out);
}
void panel_backlight(uint8_t percent) {
    if (percent > 100) percent = 100;
    if (expander) exio_write(EXIO_PWM, (uint8_t)(percent * 255 / 100));
}

static bool on_sent(esp_lcd_panel_io_handle_t io, esp_lcd_panel_io_event_data_t *data, void *ctx) {
    (void)io, (void)data, (void)ctx;
    BaseType_t woke = pdFALSE;
    xSemaphoreGiveFromISR(sent, &woke);
    return woke == pdTRUE;
}
void panel_send(int y, int rows, const uint8_t *pixels) {
    if (!lcd) return;
    xSemaphoreTake(sent, 0);
    if (esp_lcd_panel_draw_bitmap(lcd, 0, y, PANEL_W, y + rows, pixels) == ESP_OK) xSemaphoreTake(sent, pdMS_TO_TICKS(500));
}

static esp_err_t lcd_init(void) {
    /* The card slot shares the bus: its chip select stays high, and this firmware never talks to it. */
    const gpio_config_t tf = {.pin_bit_mask = 1ULL << TF_CS, .mode = GPIO_MODE_OUTPUT};
    gpio_config(&tf);
    gpio_set_level(TF_CS, 1);
    const spi_bus_config_t spi = {.mosi_io_num = LCD_MOSI, .sclk_io_num = LCD_SCLK, .miso_io_num = -1, .quadwp_io_num = -1,
                                  .quadhd_io_num = -1, .max_transfer_sz = PANEL_W * 16 * 2};
    esp_err_t e = spi_bus_initialize(SPI2_HOST, &spi, SPI_DMA_CH_AUTO);
    if (e != ESP_OK) return e;
    const esp_lcd_panel_io_spi_config_t ioc = {.dc_gpio_num = LCD_DC, .cs_gpio_num = LCD_CS, .pclk_hz = LCD_HZ, .lcd_cmd_bits = 8,
                                               .lcd_param_bits = 8, .spi_mode = 0, .trans_queue_depth = 2, .on_color_trans_done = on_sent};
    esp_lcd_panel_io_handle_t io = NULL;
    if ((e = esp_lcd_new_panel_io_spi((esp_lcd_spi_bus_handle_t)SPI2_HOST, &ioc, &io)) != ESP_OK) return e;
    const esp_lcd_panel_dev_config_t dev = {.reset_gpio_num = -1, .rgb_ele_order = LCD_RGB_ELEMENT_ORDER_RGB, .bits_per_pixel = 16};
    esp_lcd_panel_handle_t panel = NULL;
    e = esp_lcd_new_panel_st7789(io, &dev, &panel);
    if (e == ESP_OK) e = esp_lcd_panel_init(panel);
    if (e == ESP_OK) e = esp_lcd_panel_invert_color(panel, true);
    if (e == ESP_OK) e = esp_lcd_panel_disp_on_off(panel, true);
    if (e == ESP_OK) lcd = panel;
    return e;
}

static esp_err_t touch_ask(const uint8_t cmd[4], uint8_t *out, size_t n) { return i2c_master_transmit_receive(touch, cmd, 4, out, n, 50); }

bool panel_touch_waiting(void) { return touch_ok && gpio_get_level(TOUCH_INT) == 0; }

bool panel_touch_read(int *x, int *y) {
    static const uint8_t READ[4] = {0xD0, 0x07, 0x00, 0x00}, TAKEN[4] = {0xD0, 0x00, 0x02, 0xAB};
    uint8_t b[32] = {0};
    if (!touch_ok || gpio_get_level(TOUCH_INT) != 0) return false; /* the line is low while a report waits */
    esp_err_t e = touch_ask(READ, b, sizeof(b));
    i2c_master_transmit(touch, TAKEN, sizeof(TAKEN), 50);
    if (e != ESP_OK || b[2] != 0xFF) return false;
    unsigned fingers = b[3] & 0x0F, keys = b[3] >> 4, n = (keys + fingers) * 5;
    if (!fingers || fingers > 5 || n + 4 > sizeof(b)) return false;
    uint16_t sum = 0x55;
    for (unsigned i = 0; i < n; i++) sum = (uint16_t)(sum + b[4 + i]);
    if (sum != (uint16_t)(b[0] | b[1] << 8)) return false;
    const uint8_t *p = b + 4 + keys * 5; /* x low, y low, pressure, the high bits of both, event and id */
    if (!(p[4] >> 4)) return false;      /* the finger has just lifted */
    *x = p[0] | (p[3] & 0x0F) << 8;
    *y = p[1] | (p[3] & 0xF0) << 4;
    return true;
}

static void touch_init(void) {
    static const uint8_t INFO[4] = {0xD0, 0x03, 0x00, 0x00};
    uint8_t b[50];
    for (int tries = 0; tries < 5 && !touch_ok; tries++) {
        memset(b, 0, sizeof(b));
        if (touch_ask(INFO, b, sizeof(b)) == ESP_OK && b[2] == 0xCA && b[3] == 0xCA) touch_ok = true;
        else vTaskDelay(pdMS_TO_TICKS(10));
    }
}

esp_err_t panel_init(void) {
    sent = xSemaphoreCreateBinary();
    if (!sent) return ESP_ERR_NO_MEM;
    i2c_master_bus_handle_t bus = NULL;
    const i2c_master_bus_config_t bc = {.i2c_port = I2C_NUM_0, .sda_io_num = I2C_SDA, .scl_io_num = I2C_SCL,
                                        .clk_source = I2C_CLK_SRC_DEFAULT, .glitch_ignore_cnt = 7, .flags.enable_internal_pullup = true};
    esp_err_t e = i2c_new_master_bus(&bc, &bus);
    if (e != ESP_OK) return e;
    const i2c_device_config_t ec = {.device_address = EXPANDER_ADDR, .scl_speed_hz = I2C_HZ};
    const i2c_device_config_t tc = {.device_address = TOUCH_ADDR, .scl_speed_hz = TOUCH_HZ};
    i2c_master_dev_handle_t dev = NULL;
    if ((e = i2c_master_bus_add_device(bus, &ec, &dev)) != ESP_OK) return e;
    if ((e = i2c_master_bus_add_device(bus, &tc, &touch)) != ESP_OK) return e;
    expander = dev;
    /* Dark, both chips in reset and the amplifier off; then the three pins become outputs. */
    if ((e = exio_write(EXIO_PWM, 0)) != ESP_OK || (e = exio_write(EXIO_OUT, 0)) != ESP_OK || (e = exio_write(EXIO_DIR, 0x0B)) != ESP_OK) {
        expander = NULL;
        return e;
    }
    gpio_config_t irq = {.pin_bit_mask = 1ULL << TOUCH_INT, .mode = GPIO_MODE_OUTPUT};
    gpio_config(&irq);
    gpio_set_level(TOUCH_INT, 0); /* held low through the touch chip's reset */
    vTaskDelay(pdMS_TO_TICKS(20));
    exio_pin(EXIO_TOUCH_RST, true);
    exio_pin(EXIO_LCD_RST, true);
    vTaskDelay(pdMS_TO_TICKS(10));
    irq.mode = GPIO_MODE_INPUT;
    irq.pull_up_en = GPIO_PULLUP_ENABLE;
    gpio_config(&irq);
    vTaskDelay(pdMS_TO_TICKS(140));
    e = lcd_init();
    touch_init();
    return e;
}
