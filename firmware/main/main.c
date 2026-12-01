/* SPDX-License-Identifier: Apache-2.0 */
/* DroneSim: a Waveshare ESP32-C5-Touch-LCD-2.8 that sends labelled,
 * synthetic test signals for a drone detector beside it to detect. A finger on the
 * screen and a line of JSON on USB do the same things, and USB is told of
 * both, so a test program can drive it and can see what a person did.
 *
 * The USB lines are one JSON object each; README.md lists them. The Remote ID
 * part derives from the bench transmitter of RetiaLLC/esp32-c5-drone-detector
 * (Apache-2.0); see NOTICE. */
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "cJSON.h"
#include "driver/usb_serial_jtag.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "soc/lp_aon_reg.h"
#include "soc/soc.h"
#include "panel.h"
#include "screen.h"
#include "test_frames.h"
#include "tx.h"
#include "video.h"

#define FIRMWARE "dronesim-0.3.2"
#define BOARD "Waveshare ESP32-C5-Touch-LCD-2.8"

static uint32_t sequence, usb_drops, command_rejects;
static screen_opts_t opts = {.channel = 6, .high = false, .seconds = 20};
static bool screen_ok, dirty = true, video_ok;
static video_info_t video;        /* the last video run or timing run */
static int video_mhz = 5800;
static bool video_stop_asked;
static const char *video_end = "none"; /* why the last video run ended: time, stop or touch */
static char line[512];            /* the USB line being gathered */
static size_t used;
static bool overflow;
static void command(const char *text);

static uint32_t milliseconds(void) { return (uint32_t)(esp_timer_get_time() / 1000); }

static void emit(const char *event) {
    const tx_state_t *st = tx_state();
    char line[1536], mac[18];
    snprintf(mac, sizeof(mac), "%02x:%02x:%02x:%02x:%02x:%02x", st->mac[0], st->mac[1], st->mac[2], st->mac[3], st->mac[4], st->mac[5]);
    cJSON *j = cJSON_CreateObject();
    cJSON_AddNumberToObject(j, "schema", 1);
    cJSON_AddStringToObject(j, "event", event);
    cJSON_AddNumberToObject(j, "seq", ++sequence);
    cJSON_AddNumberToObject(j, "uptime_ms", milliseconds());
    cJSON_AddStringToObject(j, "firmware", FIRMWARE);
    cJSON_AddStringToObject(j, "board", BOARD);
    cJSON_AddStringToObject(j, "test_id", TEST_ID);
    cJSON_AddStringToObject(j, "wifi_mac", mac);
    cJSON_AddStringToObject(j, "mode", st->mode);
    cJSON_AddNumberToObject(j, "channel", st->channel);
    cJSON_AddNumberToObject(j, "wifi_requested_dbm", st->wifi_dbm);
    cJSON_AddNumberToObject(j, "ble_requested_dbm", st->ble_dbm);
    cJSON_AddBoolToObject(j, "ready", st->ready);
    cJSON_AddBoolToObject(j, "synthetic", true);
    cJSON_AddNumberToObject(j, "remaining_ms", tx_remaining_ms());
    cJSON_AddNumberToObject(j, "wifi_tx_accepted", st->packets);
    cJSON_AddNumberToObject(j, "errors", st->errors);
    cJSON_AddNumberToObject(j, "last_error", st->last_error);
    cJSON_AddNumberToObject(j, "ble_completion_status", st->gap_status);
    cJSON_AddStringToObject(j, "last_error_name", esp_err_to_name(st->last_error));
    cJSON_AddStringToObject(j, "error_operation", st->error_operation);
    cJSON_AddNumberToObject(j, "usb_output_drops", usb_drops);
    cJSON_AddNumberToObject(j, "command_rejects", command_rejects);
    cJSON_AddNumberToObject(j, "free_heap", esp_get_free_heap_size());
    cJSON_AddNumberToObject(j, "min_free_heap", esp_get_minimum_free_heap_size());
    cJSON_AddStringToObject(j, "started_by", st->started_by);
    cJSON_AddNumberToObject(j, "option_channel", opts.channel);
    cJSON_AddStringToObject(j, "option_power", opts.high ? "high" : "low");
    cJSON_AddNumberToObject(j, "option_seconds", opts.seconds);
    cJSON_AddBoolToObject(j, "screen", screen_ok);
    cJSON_AddBoolToObject(j, "touch", panel_touch_ok());
    cJSON_AddBoolToObject(j, "video_ready", video_ok);
    cJSON_AddNumberToObject(j, "video_mhz", video_mhz);
    cJSON_AddNumberToObject(j, "video_dac_hz", video.dac_hz);
    cJSON_AddNumberToObject(j, "video_cycles_x16", video.cycles_x16);
    cJSON_AddNumberToObject(j, "video_active_samples", video.active);
    cJSON_AddNumberToObject(j, "video_line_samples", video.line_samples);
    cJSON_AddNumberToObject(j, "video_fields", video.fields);
    cJSON_AddNumberToObject(j, "video_slips", video.slips);
    cJSON_AddNumberToObject(j, "video_late_max_ns", video.late_max_ns);
    {
        char ll[64];
        snprintf(ll, sizeof(ll), "%u %u %u %u %u %u %u %u", video.late_lines[0], video.late_lines[1], video.late_lines[2], video.late_lines[3],
                 video.late_lines[4], video.late_lines[5], video.late_lines[6], video.late_lines[7]);
        cJSON_AddStringToObject(j, "video_late_lines", ll);
    }
    cJSON_AddNumberToObject(j, "video_field_us", video.field_us);
    cJSON_AddStringToObject(j, "video_end", video_end);
    if (!cJSON_PrintPreallocated(j, line, sizeof(line) - 2, false)) {
        cJSON_Delete(j);
        usb_drops++;
        return;
    }
    cJSON_Delete(j);
    size_t n = strlen(line);
    line[n++] = '\n';
    if (usb_serial_jtag_write_bytes(line, n, 0) != (int)n) {
        usb_drops++;
        usb_serial_jtag_write_bytes("\n", 1, 0);
    }
}

static void report(tx_result_t r) {
    if (r == TX_REJECTED) command_rejects++;
    emit(r == TX_STARTED ? "started" : r == TX_REJECTED ? "command_rejected" : "tx_error");
    dirty = true;
}

/* Whatever USB has brought: whole lines go to command(). */
static void usb_poll(int wait_ms) {
    char input[128];
    int n = usb_serial_jtag_read_bytes(input, sizeof(input), pdMS_TO_TICKS(wait_ms));
    for (int i = 0; i < n; i++) {
        if (input[i] == '\n') {
            if (overflow) {
                command_rejects++;
                emit("command_rejected");
            } else if (used) {
                line[used] = 0;
                command(line);
            }
            used = 0;
            overflow = false;
        } else if (input[i] != '\r') {
            if (used < sizeof(line) - 1) line[used++] = input[i];
            else overflow = true;
        }
    }
}

/* Asked once a field while the video is sent. Only "stop" and "status" are
 * taken then; a finger anywhere on the glass stops it. */
static bool video_stop(void) {
    usb_poll(0); /* nothing is reported by itself meanwhile: a status line costs lines of the picture */
    if (video_stop_asked) {
        video_end = "stop";
    } else if (tx_video_due()) {
        video_end = "time";
    } else if (panel_touch_waiting()) {
        /* The touch chip has something to say. Only a finger ends the run: a run of 120 s
         * ended after 38 s with nobody at the board (1 Dec 2026). Reading costs some lines. */
        int x, y;
        if (!panel_touch_read(&x, &y)) return false;
        video_end = "touch";
    } else {
        return false;
    }
    return true;
}

/* Wait until no finger is on the glass and the touch chip has nothing left
 * to say, so that the press which began something does not end it. */
static void touch_release(void) {
    uint32_t began = milliseconds(), quiet = began;
    int x, y;
    while (milliseconds() - began < 3000 && milliseconds() - quiet < 300) {
        if (panel_touch_waiting()) {
            panel_touch_read(&x, &y);
            quiet = milliseconds();
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}

/* The whole of a video run: it returns when the carrier is off again. */
static void video_send(int mhz, int dev_khz, int seconds, const char *by) {
    if (!video_ok || mhz < VIDEO_MHZ_MIN || mhz > VIDEO_MHZ_MAX || mhz % 20 || dev_khz < VIDEO_DEV_KHZ_MIN || dev_khz > VIDEO_DEV_KHZ_MAX) {
        command_rejects++;
        emit("command_rejected");
        return;
    }
    tx_result_t r = tx_video_begin(mhz, seconds, by);
    if (r != TX_STARTED) {
        if (r == TX_REJECTED) command_rejects++;
        emit(r == TX_REJECTED ? "command_rejected" : "tx_error");
        return;
    }
    video_mhz = mhz;
    if (screen_ok) screen_paint(tx_state(), &opts, panel_touch_ok(), false);
    emit("started");
    touch_release();
    vTaskDelay(pdMS_TO_TICKS(30)); /* the line leaves before interrupts are held off */
    video_stop_asked = false;
    video_end = "none";
    bool timed_out;
    video_run((unsigned)mhz, (unsigned)dev_khz, video_stop, &video);
    timed_out = tx_video_due() && !video_stop_asked;
    bool back = tx_video_end();
    touch_release();
    emit(!back ? "tx_error" : timed_out ? "timeout_stopped" : "stopped");
    dirty = true;
}

/* A finger, or a "tap" over USB, at a place on the screen. */
static void press(int x, int y, const char *by) {
    screen_hit_t h = screen_hit(x, y);
    if (h == HIT_NONE) return;
    dirty = true;
    if (h == HIT_STOP) {
        tx_stop();
        emit("stopped");
    } else if (h >= HIT_CHANNEL) {
        screen_next(&opts, h);
        emit("options");
    } else if (h == HIT_VIDEO) {
        video_send(video_mhz, VIDEO_DEV_KHZ_DEFAULT, opts.seconds, by);
    } else if (h < HIT_MODE0 + TX_MODES) {
        const char *m = TX_MODE_NAMES[h - HIT_MODE0];
        if (!strcmp(tx_state()->mode, m)) { /* the row that is sending: a second press ends it */
            tx_stop();
            emit("stopped");
        } else {
            report(tx_start(m, opts.channel, opts.seconds, opts.high ? 10 : 2, opts.high ? 0 : -12, by));
        }
    }
}

static bool whole(const cJSON *n, double fallback, int *out) {
    double v = cJSON_IsNumber(n) ? n->valuedouble : fallback;
    if (!isfinite(v) || v != floor(v) || v < -100000 || v > 100000) return false;
    *out = (int)v;
    return true;
}

static void command(const char *text) {
    cJSON *j = cJSON_Parse(text);
    const cJSON *cmd = cJSON_IsObject(j) ? cJSON_GetObjectItemCaseSensitive(j, "cmd") : NULL;
    const char *c = cJSON_IsString(cmd) ? cmd->valuestring : "";
    if (!strcmp(c, "status")) {
        emit("tx_status");
    } else if (!strcmp(tx_state()->mode, TX_VIDEO_MODE)) {
        /* The video is on the air and this was called from inside it. */
        if (!strcmp(c, "stop")) {
            video_stop_asked = true;
        } else {
            command_rejects++;
            emit("command_rejected");
        }
    } else if (!strcmp(c, "video_bench")) {
        /* The video's timing with nothing sent. */
        int n;
        if (video_ok && whole(cJSON_GetObjectItemCaseSensitive(j, "fields"), 50, &n) && n >= 1 && n <= 500) {
            video_bench((unsigned)n, &video);
            emit("video_bench");
        } else {
            command_rejects++;
            emit("command_rejected");
        }
    } else if (!strcmp(c, "stop")) {
        tx_stop();
        emit("stopped");
        dirty = true;
    } else if (!strcmp(c, "boot")) {
        /* Restart, or restart into the ROM loader so a bench can reflash without a button. */
        const cJSON *bm = cJSON_GetObjectItemCaseSensitive(j, "mode");
        bool rom = cJSON_IsString(bm) && !strcmp(bm->valuestring, "rom");
        tx_stop();
        emit("rebooting");
        vTaskDelay(pdMS_TO_TICKS(250));
        if (rom) REG_SET_FIELD(LP_AON_SYS_CFG_REG, LP_AON_FORCE_DOWNLOAD_BOOT, 1);
        esp_restart();
    } else if (!strcmp(c, "tap")) {
        int x, y;
        if (whole(cJSON_GetObjectItemCaseSensitive(j, "x"), -1, &x) && whole(cJSON_GetObjectItemCaseSensitive(j, "y"), -1, &y) &&
            screen_hit(x, y) != HIT_NONE) {
            press(x, y, "usb");
        } else {
            command_rejects++;
            emit("command_rejected");
        }
    } else if (!strcmp(c, "start")) {
        const cJSON *m = cJSON_GetObjectItemCaseSensitive(j, "mode");
        int seconds, channel, w, b, mhz, dev;
        if (cJSON_IsString(m) && !strcmp(m->valuestring, TX_VIDEO_MODE)) {
            if (whole(cJSON_GetObjectItemCaseSensitive(j, "duration_s"), 20, &seconds) &&
                whole(cJSON_GetObjectItemCaseSensitive(j, "mhz"), 5800, &mhz) &&
                whole(cJSON_GetObjectItemCaseSensitive(j, "dev_khz"), VIDEO_DEV_KHZ_DEFAULT, &dev)) {
                video_send(mhz, dev, seconds, "usb");
            } else {
                report(TX_REJECTED);
            }
        } else if (cJSON_IsString(m) && whole(cJSON_GetObjectItemCaseSensitive(j, "duration_s"), 20, &seconds) &&
            whole(cJSON_GetObjectItemCaseSensitive(j, "channel"), 6, &channel) &&
            whole(cJSON_GetObjectItemCaseSensitive(j, "wifi_dbm"), 2, &w) && whole(cJSON_GetObjectItemCaseSensitive(j, "ble_dbm"), -12, &b)) {
            report(tx_start(m->valuestring, channel, seconds, w, b, "usb"));
        } else {
            report(TX_REJECTED);
        }
    } else {
        command_rejects++;
        emit("command_rejected");
    }
    cJSON_Delete(j);
}

void app_main(void) {
    usb_serial_jtag_driver_config_t usb = {.tx_buffer_size = 4096, .rx_buffer_size = 2048};
    ESP_ERROR_CHECK(usb_serial_jtag_driver_install(&usb));
    video_ok = video_init();            /* before the radio takes its memory */
    screen_ok = panel_init() == ESP_OK; /* with a dead screen it still answers USB */
    bool ready = tx_init();
    if (screen_ok) {
        screen_paint(tx_state(), &opts, panel_touch_ok(), false);
        panel_backlight(80);
        dirty = false;
    }
    emit(ready ? "boot_idle" : "tx_error");

    bool finger = false;
    uint32_t last_status = 0, last_touch = 0;
    unsigned shown_left = 0;
    for (;;) {
        usb_poll(20);
        uint32_t now = milliseconds();
        int x, y;
        if (panel_touch_read(&x, &y)) {
            /* One press, one action: the finger must have been away for a moment. */
            if (!finger && now - last_touch > 250) press(x, y, "touch");
            finger = true;
            last_touch = now;
        } else if (finger && now - last_touch > 120) {
            finger = false;
        }
        tx_tick_t t = tx_tick();
        if (t != TX_TICK_NONE) {
            emit(t == TX_TICK_TIMEOUT ? "timeout_stopped" : "tx_error");
            dirty = true;
        }
        if (now - last_status >= 2000) {
            last_status = now;
            emit("tx_status");
        }
        if (screen_ok) {
            unsigned left = (tx_remaining_ms() + 999) / 1000;
            if (dirty) screen_paint(tx_state(), &opts, panel_touch_ok(), false);
            else if (left != shown_left) screen_paint(tx_state(), &opts, panel_touch_ok(), true);
            shown_left = left;
            dirty = false;
        }
    }
}
