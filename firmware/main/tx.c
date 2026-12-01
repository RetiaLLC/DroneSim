/* SPDX-License-Identifier: Apache-2.0 */
/* The Wi-Fi and Bluetooth side. Taken from the bench Remote ID transmitter of
 * RetiaLLC/esp32-c5-drone-detector (transmitter/main/main.c, firmware
 * c5-test-tx-0.2.0, Apache-2.0) with its behaviour kept: one mode at a time, a locally administered address, the
 * two bench channels, the two power steps, and a deadline on every run. The
 * frames themselves come from that project's test_frames.c, compiled as is. */
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "esp_bt.h"
#include "esp_bt_main.h"
#include "esp_event.h"
#include "esp_gap_ble_api.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "nvs_flash.h"
#include "test_frames.h"
#include "tx.h"

const char *const TX_MODE_NAMES[TX_MODES] = {"wifi_beacon", "wifi_nan",   "ble_legacy",   "ble_extended",
                                             "ble_coded",   "french",     "wifi_link_lab"};

enum { EV_PARAMS = 1, EV_DATA = 2, EV_START = 4, EV_STOP = 8, EV_CLEAR = 16 };
static EventGroupHandle_t events;
static tx_state_t st = {.mode = "idle", .error_operation = "none", .started_by = "none", .channel = 6, .wifi_dbm = 2, .ble_dbm = -12};
static volatile int gap_status;
static uint8_t counter;
static bool ble_running;
static uint32_t last_tx;

static uint32_t now_ms(void) { return (uint32_t)(esp_timer_get_time() / 1000); }
const tx_state_t *tx_state(void) {
    st.gap_status = gap_status;
    return &st;
}
bool tx_active(void) { return strcmp(st.mode, "idle") != 0; }
uint32_t tx_remaining_ms(void) {
    uint32_t now = now_ms();
    return st.deadline_ms > now ? (uint32_t)(st.deadline_ms - now) : 0;
}

static bool check(esp_err_t e, const char *operation) {
    if (e == ESP_OK) return true;
    st.last_error = e;
    st.errors++;
    snprintf(st.error_operation, sizeof(st.error_operation), "%s", operation);
    return false;
}
#define CHECK(expr) check((expr), #expr)

static void gap(esp_gap_ble_cb_event_t e, esp_ble_gap_cb_param_t *p) {
    switch (e) {
    case ESP_GAP_BLE_EXT_ADV_SET_PARAMS_COMPLETE_EVT: gap_status = p->ext_adv_set_params.status; xEventGroupSetBits(events, EV_PARAMS); break;
    case ESP_GAP_BLE_EXT_ADV_DATA_SET_COMPLETE_EVT: gap_status = p->ext_adv_data_set.status; xEventGroupSetBits(events, EV_DATA); break;
    case ESP_GAP_BLE_EXT_ADV_START_COMPLETE_EVT: gap_status = p->ext_adv_start.status; xEventGroupSetBits(events, EV_START); break;
    case ESP_GAP_BLE_EXT_ADV_STOP_COMPLETE_EVT: gap_status = p->ext_adv_stop.status; xEventGroupSetBits(events, EV_STOP); break;
    case ESP_GAP_BLE_EXT_ADV_SET_CLEAR_COMPLETE_EVT: gap_status = p->ext_adv_clear.status; xEventGroupSetBits(events, EV_CLEAR); break;
    default: break;
    }
}

static bool wait_gap(unsigned bit, esp_err_t err) {
    if (!check(err, "BLE API")) return false;
    EventBits_t got = xEventGroupWaitBits(events, bit, pdTRUE, pdFALSE, pdMS_TO_TICKS(1500));
    if (!(got & bit) || gap_status != ESP_BT_STATUS_SUCCESS) {
        char detail[96];
        snprintf(detail, sizeof(detail), "BLE event=%u status=%d timeout=%d", bit, gap_status, !(got & bit));
        return check(ESP_FAIL, detail);
    }
    return true;
}

bool tx_stop(void) {
    strcpy(st.mode, "idle");
    st.deadline_ms = 0;
    if (ble_running) {
        uint8_t instance = 0;
        xEventGroupClearBits(events, EV_STOP);
        if (!wait_gap(EV_STOP, esp_ble_gap_ext_adv_stop(1, &instance))) {
            st.ready = false; /* advertising could not be confirmed off: nothing more starts */
            return false;
        }
        ble_running = false;
    }
    return true;
}

static bool start_ble(const char *which, unsigned seconds) {
    bool legacy = !strcmp(which, "ble_legacy"), coded = !strcmp(which, "ble_coded");
    /* Reset the advertising set before changing legacy/extended properties. */
    xEventGroupClearBits(events, EV_CLEAR);
    if (!wait_gap(EV_CLEAR, esp_ble_gap_ext_adv_set_clear())) return false;
    esp_ble_gap_ext_adv_params_t p = {
        .type = legacy ? ESP_BLE_GAP_SET_EXT_ADV_PROP_LEGACY_NONCONN : 0,
        .interval_min = 160, .interval_max = 160, .channel_map = ADV_CHNL_ALL,
        .own_addr_type = BLE_ADDR_TYPE_PUBLIC, .filter_policy = ADV_FILTER_ALLOW_SCAN_ANY_CON_ANY,
        .primary_phy = coded ? ESP_BLE_GAP_PHY_CODED : ESP_BLE_GAP_PHY_1M,
        .secondary_phy = coded ? ESP_BLE_GAP_PHY_CODED : ESP_BLE_GAP_PHY_1M,
        .sid = 0, .scan_req_notif = false, .tx_power = st.ble_dbm};
    xEventGroupClearBits(events, EV_PARAMS);
    if (!wait_gap(EV_PARAMS, esp_ble_gap_ext_adv_set_params(0, &p))) return false;
    uint8_t data[256];
    int n = test_ble(legacy, counter++, data, sizeof(data));
    if (n < 0) return check(ESP_FAIL, "build BLE payload");
    xEventGroupClearBits(events, EV_DATA);
    if (!wait_gap(EV_DATA, esp_ble_gap_config_ext_adv_data_raw(0, n, data))) return false;
    /* The controller's own limit, a little after ours, in case this program stalls. */
    esp_ble_gap_ext_adv_t adv = {.instance = 0, .duration = (seconds + 2) * 100, .max_events = 0};
    xEventGroupClearBits(events, EV_START);
    ble_running = true;
    return wait_gap(EV_START, esp_ble_gap_ext_adv_start(1, &adv));
}

static bool valid_mode(const char *m) {
    for (int i = 0; i < TX_MODES; i++)
        if (!strcmp(m, TX_MODE_NAMES[i])) return true;
    return false;
}

tx_result_t tx_start(const char *mode, int channel, int seconds, int wifi_dbm, int ble_dbm, const char *by) {
    if (!st.ready || !mode || !valid_mode(mode)) return TX_REJECTED;
    if (seconds < 1 || seconds > TX_SECONDS_MAX || (channel != 6 && channel != 36)) return TX_REJECTED;
    if ((wifi_dbm != 2 && wifi_dbm != 10) || (ble_dbm != -12 && ble_dbm != 0)) return TX_REJECTED;
    if (!tx_stop()) return TX_FAILED;
    st.last_error = 0;
    strcpy(st.error_operation, "none");
    st.wifi_dbm = wifi_dbm;
    st.ble_dbm = ble_dbm;
    bool ok;
    if (!strncmp(mode, "ble_", 4)) {
        ok = start_ble(mode, (unsigned)seconds);
    } else {
        st.channel = channel;
        /* 6 Mbps OFDM on the chosen band, as the bench transmitter sends it. */
        wifi_tx_rate_config_t rate = {.phymode = channel > 14 ? WIFI_PHY_MODE_11A : WIFI_PHY_MODE_11G, .rate = WIFI_PHY_RATE_6M};
        ok = CHECK(esp_wifi_set_channel(channel, WIFI_SECOND_CHAN_NONE)) && CHECK(esp_wifi_config_80211_tx(WIFI_IF_STA, &rate)) &&
             CHECK(esp_wifi_set_max_tx_power(wifi_dbm * 4));
    }
    if (!ok) {
        tx_stop();
        return TX_FAILED;
    }
    snprintf(st.mode, sizeof(st.mode), "%s", mode);
    snprintf(st.started_by, sizeof(st.started_by), "%s", by);
    st.deadline_ms = (uint64_t)now_ms() + (uint64_t)seconds * 1000;
    last_tx = 0;
    return TX_STARTED;
}

tx_tick_t tx_tick(void) {
    uint32_t now = now_ms();
    if (st.deadline_ms && now >= st.deadline_ms) {
        tx_stop();
        return TX_TICK_TIMEOUT;
    }
    if (!tx_active() || !strncmp(st.mode, "ble_", 4) || !strcmp(st.mode, TX_VIDEO_MODE)) return TX_TICK_NONE;
    if (now - last_tx < (!strcmp(st.mode, "wifi_link_lab") ? 20u : 200u)) return TX_TICK_NONE;
    last_tx = now;
    uint8_t frame[512];
    int len = test_wifi(st.mode, st.channel, counter++, st.mac, frame, sizeof(frame));
    if (len > 0 && CHECK(esp_wifi_80211_tx(WIFI_IF_STA, frame, len, true))) {
        st.packets++;
        return TX_TICK_NONE;
    }
    if (len <= 0) check(ESP_FAIL, "build Wi-Fi frame");
    tx_stop();
    return TX_TICK_ERROR;
}

static bool initialize(void) {
    if (!CHECK(nvs_flash_init()) || !CHECK(esp_event_loop_create_default())) return false;
    wifi_init_config_t wc = WIFI_INIT_CONFIG_DEFAULT();
    if (!CHECK(esp_wifi_init(&wc)) || !CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM)) || !CHECK(esp_wifi_set_mode(WIFI_MODE_STA))) return false;
    if (!CHECK(esp_wifi_get_mac(WIFI_IF_STA, st.mac))) return false;
    st.mac[0] = (st.mac[0] | 2) & 0xfe; /* Own local address; never impersonate a real drone vendor. */
    if (!CHECK(esp_wifi_set_mac(WIFI_IF_STA, st.mac)) || !CHECK(esp_wifi_set_country_code("DE", false)) || !CHECK(esp_wifi_start())) return false;
    if (!CHECK(esp_wifi_set_band_mode(WIFI_BAND_MODE_AUTO)) || !CHECK(esp_wifi_set_max_tx_power(8))) return false;
    esp_bt_controller_config_t bc = BT_CONTROLLER_INIT_CONFIG_DEFAULT();
    if (!CHECK(esp_bt_controller_init(&bc)) || !CHECK(esp_bt_controller_enable(ESP_BT_MODE_BLE))) return false;
    if (!CHECK(esp_bluedroid_init()) || !CHECK(esp_bluedroid_enable()) || !CHECK(esp_ble_gap_register_callback(gap))) return false;
    return true;
}

tx_result_t tx_video_begin(int mhz, int seconds, const char *by) {
    if (!st.ready || seconds < 1 || seconds > TX_SECONDS_MAX) return TX_REJECTED;
    if (!tx_stop()) return TX_FAILED;
    st.last_error = 0;
    strcpy(st.error_operation, "none");
    if (!CHECK(esp_wifi_stop())) return TX_FAILED;
    st.channel = mhz;
    strcpy(st.mode, TX_VIDEO_MODE);
    snprintf(st.started_by, sizeof(st.started_by), "%s", by);
    st.deadline_ms = (uint64_t)now_ms() + (uint64_t)seconds * 1000;
    return TX_STARTED;
}

bool tx_video_due(void) { return !st.deadline_ms || now_ms() >= st.deadline_ms; }

bool tx_video_end(void) {
    strcpy(st.mode, "idle");
    st.deadline_ms = 0;
    st.channel = 6;
    if (!CHECK(esp_wifi_start()) || !CHECK(esp_wifi_set_band_mode(WIFI_BAND_MODE_AUTO)) || !CHECK(esp_wifi_set_max_tx_power(8))) {
        st.ready = false;
        return false;
    }
    return true;
}

bool tx_init(void) {
    events = xEventGroupCreate();
    configASSERT(events);
    st.ready = initialize();
    return st.ready;
}
