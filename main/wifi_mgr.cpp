#include "wifi_mgr.h"

#include <stdio.h>
#include <string.h>

#include "board.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/task.h"
#include "mdns.h"
#include "state.h"

static const char* TAG = "wifi";

static constexpr int kConnectedBit = BIT0;

static EventGroupHandle_t s_events = nullptr;
static esp_netif_t* s_staNetif = nullptr;
static esp_netif_t* s_apNetif = nullptr;

static bool s_staConnected = false;
static bool s_apActive = false;
static bool s_provisioned = false;
static bool s_mdnsStarted = false;
static char s_apSsid[33] = {0};

static uint32_t nowMs() {
    return (uint32_t)(esp_timer_get_time() / 1000);
}

const char* wifiApSsid() {
    return s_apSsid;
}

bool wifiIsProvisioned() {
    return s_provisioned;
}

static void applyApConfig() {
    wifi_config_t wc = {};
    snprintf((char*)wc.ap.ssid, sizeof(wc.ap.ssid), "%.31s", s_apSsid);
    wc.ap.ssid_len = (uint8_t)strlen(s_apSsid);
    wc.ap.channel = 6;
    wc.ap.max_connection = 4;
    wc.ap.authmode = WIFI_AUTH_WPA2_PSK;
    snprintf((char*)wc.ap.password, sizeof(wc.ap.password), "airnut1234");
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_AP, &wc));
}

static void startAp() {
    applyApConfig();
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_APSTA));
    s_apActive = true;
    statePatchWifi(s_staConnected, true, s_provisioned,
                   s_staConnected ? nullptr : "192.168.4.1", 0);
    ESP_LOGI(TAG, "AP '%s' (password airnut1234)", s_apSsid);
}

static void stopAp() {
    if (!s_staConnected) return;
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    s_apActive = false;
    statePatchWifi(s_staConnected, false, s_provisioned, nullptr, 0);
    ESP_LOGI(TAG, "AP stopped, station only");
}

static void mdnsStartOnce() {
    if (s_mdnsStarted) return;
    if (mdns_init() != ESP_OK) return;
    mdns_hostname_set("airnut");
    mdns_instance_name_set("Airnut Air Monitor");
    mdns_service_add(nullptr, "_http", "_tcp", 80, nullptr, 0);
    s_mdnsStarted = true;
    ESP_LOGI(TAG, "mDNS airnut.local online");
}

static void wifiEventHandler(void*, esp_event_base_t base, int32_t id, void* data) {
    if (base == WIFI_EVENT) {
        switch (id) {
            case WIFI_EVENT_STA_START:
                break;
            case WIFI_EVENT_STA_CONNECTED:
                ESP_LOGI(TAG, "station connected, waiting for IP");
                break;
            case WIFI_EVENT_STA_DISCONNECTED: {
                s_staConnected = false;
                xEventGroupClearBits(s_events, kConnectedBit);
                statePatchWifi(false, s_apActive, s_provisioned,
                               s_apActive ? "192.168.4.1" : "0.0.0.0", 0);
                break;
            }
            case WIFI_EVENT_SCAN_DONE:
                break;
            default:
                break;
        }
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        auto* ev = (ip_event_got_ip_t*)data;
        char ip[16];
        snprintf(ip, sizeof(ip), IPSTR, IP2STR(&ev->ip_info.ip));

        wifi_ap_record_t ap{};
        int rssi = 0;
        if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) rssi = ap.rssi;

        s_staConnected = true;
        s_provisioned = true;
        xEventGroupSetBits(s_events, kConnectedBit);
        statePatchWifi(true, s_apActive, true, ip, rssi);
        mdnsStartOnce();
        ESP_LOGI(TAG, "got IP %s rssi %d", ip, rssi);
    }
}

static void wifiTask(void*) {
    uint32_t lastAttempt = 0;
    uint32_t disconnectedSince = 0;

    for (;;) {
        const AppConfig cfg = stateGetConfig();

        if (cfg.wifiSsid[0] && !s_staConnected) {
            const uint32_t now = nowMs();
            if (disconnectedSince == 0) disconnectedSince = now;
            if (now - lastAttempt > 10000) {
                lastAttempt = now;
                ESP_LOGI(TAG, "connecting to '%s'", cfg.wifiSsid);
                esp_wifi_connect();
            }
            // If the saved network never comes back, expose the setup AP again.
            if (!s_apActive && now - disconnectedSince > 45000) {
                startAp();
            }
        } else {
            disconnectedSince = 0;
        }

        if (s_staConnected) {
            wifi_ap_record_t ap{};
            if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) {
                statePatchWifi(true, s_apActive, s_provisioned, nullptr, ap.rssi);
            }
        }

        vTaskDelay(pdMS_TO_TICKS(2000));
    }
}

void wifiInit() {
    s_events = xEventGroupCreate();
    configASSERT(s_events);

    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    s_staNetif = esp_netif_create_default_wifi_sta();
    s_apNetif = esp_netif_create_default_wifi_ap();
    esp_netif_set_hostname(s_staNetif, "airnut");

    const AppConfig cfg = stateGetConfig();
    s_provisioned = (cfg.wifiSsid[0] != 0);

    uint8_t mac[6] = {0};
    esp_read_mac(mac, ESP_MAC_WIFI_SOFTAP);
    snprintf(s_apSsid, sizeof(s_apSsid), "Airnut-%02X%02X", mac[4], mac[5]);

    wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&init));

#if defined(CONFIG_IDF_TARGET_ESP32C5)
    // C5 is dual-band. The country code has to be set before start, otherwise
    // 5 GHz channels stay unavailable (world-safe "01" plan). Change "CN" to
    // your local regulatory domain if the device is used elsewhere.
    if (esp_wifi_set_country_code("CN", true) != ESP_OK) {
        ESP_LOGW(TAG, "could not set country code CN");
    }
    // Keep the AP on 2.4 GHz for compatibility but let the station scan and
    // connect on both bands (IDF 5.5 API).
    if (esp_wifi_set_band_mode(WIFI_BAND_MODE_AUTO) != ESP_OK) {
        ESP_LOGW(TAG, "could not enable dual-band mode, staying on 2.4 GHz");
    }
#endif
    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID,
                                               wifiEventHandler, nullptr));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP,
                                               wifiEventHandler, nullptr));

    wifi_config_t sta = {};
    if (s_provisioned) {
        snprintf((char*)sta.sta.ssid, sizeof(sta.sta.ssid), "%.31s", cfg.wifiSsid);
        snprintf((char*)sta.sta.password, sizeof(sta.sta.password), "%.63s", cfg.wifiPass);
        sta.sta.threshold.authmode = WIFI_AUTH_OPEN;
    }

    if (s_provisioned) {
        ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
        ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &sta));
        ESP_ERROR_CHECK(esp_wifi_start());
        esp_wifi_set_ps(WIFI_PS_NONE);
        esp_wifi_connect();   // don't wait for the first 10 s retry tick
    } else {
        ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_APSTA));
        applyApConfig();
        ESP_ERROR_CHECK(esp_wifi_start());
        s_apActive = true;
        statePatchWifi(false, true, false, "192.168.4.1", 0);
        ESP_LOGI(TAG, "first boot, provisioning AP '%s'", s_apSsid);
    }
}

void wifiStart() {
    xTaskCreatePinnedToCore(wifiTask, "wifi", 4096, nullptr, 4, nullptr, 0);
}

bool wifiConnect(const char* ssid, const char* pass, int timeoutMs) {
    if (ssid == nullptr || ssid[0] == 0) return false;

    xEventGroupClearBits(s_events, kConnectedBit);

    wifi_config_t wc = {};
    snprintf((char*)wc.sta.ssid, sizeof(wc.sta.ssid), "%.31s", ssid);
    snprintf((char*)wc.sta.password, sizeof(wc.sta.password), "%.63s", pass ? pass : "");
    wc.sta.threshold.authmode = WIFI_AUTH_OPEN;

    if (!s_apActive) startAp();          // keep the config page reachable
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_APSTA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &wc));
    esp_wifi_disconnect();
    vTaskDelay(pdMS_TO_TICKS(200));
    esp_wifi_connect();

    const EventBits_t bits = xEventGroupWaitBits(s_events, kConnectedBit,
                                                 pdFALSE, pdTRUE,
                                                 pdMS_TO_TICKS(timeoutMs));
    if ((bits & kConnectedBit) == 0) {
        ESP_LOGW(TAG, "connect to '%s' failed", ssid);
        return false;
    }

    AppConfig cfg = stateGetConfig();
    snprintf(cfg.wifiSsid, sizeof(cfg.wifiSsid), "%.32s", ssid);
    snprintf(cfg.wifiPass, sizeof(cfg.wifiPass), "%.64s", pass ? pass : "");
    stateSaveConfig(cfg);
    s_provisioned = true;
    statePatchWifi(true, s_apActive, true, nullptr, 0);
    ESP_LOGI(TAG, "provisioned to '%s'", ssid);
    return true;
}

int wifiScan(WifiApInfo* out, int max) {
    if (out == nullptr || max <= 0) return 0;

    if (!s_apActive && !s_staConnected) {
        startAp();
    }

    wifi_scan_config_t sc = {};
    sc.show_hidden = false;
    if (esp_wifi_scan_start(&sc, true) != ESP_OK) return 0;

    uint16_t count = 0;
    esp_wifi_scan_get_ap_num(&count);
    if (count == 0) return 0;
    if (count > (uint16_t)max) count = (uint16_t)max;

    static wifi_ap_record_t recs[24];
    uint16_t want = count;
    if (esp_wifi_scan_get_ap_records(&want, recs) != ESP_OK) return 0;

    int n = 0;
    for (int i = 0; i < (int)want; ++i) {
        if (recs[i].ssid[0] == 0) continue;
        snprintf(out[n].ssid, sizeof(out[n].ssid), "%.32s", (const char*)recs[i].ssid);
        out[n].rssi = recs[i].rssi;
        out[n].auth = (uint8_t)recs[i].authmode;
        out[n].channel = recs[i].primary;
        out[n].is5g = recs[i].primary > 14;
        ++n;
    }
    return n;
}

bool wifiSetAp(bool enabled) {
    if (enabled) {
        startAp();
        return true;
    }
    if (!s_staConnected) return false;
    stopAp();
    return true;
}

void wifiForget() {
    AppConfig cfg = stateGetConfig();
    cfg.wifiSsid[0] = 0;
    cfg.wifiPass[0] = 0;
    stateSaveConfig(cfg);

    s_provisioned = false;
    s_staConnected = false;
    esp_wifi_disconnect();
    startAp();
    statePatchWifi(false, true, false, "192.168.4.1", 0);
    ESP_LOGW(TAG, "wifi credentials cleared");
}
