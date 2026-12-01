/* SPDX-License-Identifier: Apache-2.0 */
/* What DroneSim can put on the air by Wi-Fi and Bluetooth, and nothing else:
 * the bench Remote ID transmitter's modes, with its limits. Every start has an end time. */
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define TX_MODES 7
#define TX_SECONDS_MAX 120
extern const char *const TX_MODE_NAMES[TX_MODES];

typedef struct {
    char mode[24]; /* "idle" or one of TX_MODE_NAMES */
    char error_operation[96];
    char started_by[8]; /* "usb", "touch" or "none" */
    uint8_t mac[6];
    int channel, wifi_dbm, ble_dbm, last_error, gap_status;
    uint32_t packets, errors;
    uint64_t deadline_ms; /* 0 while idle */
    bool ready;
} tx_state_t;

typedef enum { TX_STARTED, TX_REJECTED, TX_FAILED } tx_result_t;
typedef enum { TX_TICK_NONE, TX_TICK_TIMEOUT, TX_TICK_ERROR } tx_tick_t;

bool tx_init(void);
const tx_state_t *tx_state(void);
bool tx_active(void);
uint32_t tx_remaining_ms(void);
/* Channel 6 or 36; whole seconds, 1 to 120; Wi-Fi 2 or 10 dBm; BLE -12 or 0 dBm. */
tx_result_t tx_start(const char *mode, int channel, int seconds, int wifi_dbm, int ble_dbm, const char *by);
bool tx_stop(void);
/* The analog video mode (video.c) borrows the radio: this stops what runs,
 * stops the Wi-Fi driver and marks the state as "video_analog" at mhz for
 * the seconds. tx_video_end gives the radio back; false if it did not come
 * back, and then nothing starts until a restart. */
#define TX_VIDEO_MODE "video_analog"
tx_result_t tx_video_begin(int mhz, int seconds, const char *by);
bool tx_video_end(void);
bool tx_video_due(void); /* true once its time is over */
/* Call every 20 ms or so: sends the Wi-Fi frames that are due and ends a run at its time. */
tx_tick_t tx_tick(void);
