#include "state.h"

#include <stdio.h>
#include <string.h>

#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "nvs.h"
#include "nvs_flash.h"

static const char* TAG = "state";

static SemaphoreHandle_t s_lock = nullptr;
static AppConfig     s_cfg{};
static SensorData    s_sensors{};
static RuntimeState  s_runtime{};
static int64_t       s_bootUs = 0;

struct StoredConfig {
    uint32_t  magic;
    uint16_t  version;
    uint16_t  reserved;
    AppConfig cfg;
};

static constexpr uint32_t kStoreMagic = 0x414E5554;  // "ANUT"
static constexpr uint16_t kStoreVer   = 1;

static void copyStr(char* dst, size_t dstSize, const char* src) {
    if (dstSize == 0) return;
    if (src == nullptr) {
        dst[0] = 0;
        return;
    }
    snprintf(dst, dstSize, "%s", src);
}

static void lock() {
    if (s_lock) xSemaphoreTake(s_lock, portMAX_DELAY);
}

static void unlock() {
    if (s_lock) xSemaphoreGive(s_lock);
}

static void loadConfig() {
    nvs_handle_t h;
    esp_err_t err = nvs_open("airnut", NVS_READONLY, &h);
    if (err != ESP_OK) {
        ESP_LOGI(TAG, "no stored config (%s), using defaults", esp_err_to_name(err));
        return;
    }

    StoredConfig st{};
    size_t len = sizeof(st);
    err = nvs_get_blob(h, "cfg", &st, &len);
    if (err == ESP_OK && len >= sizeof(StoredConfig) &&
        st.magic == kStoreMagic && st.version == kStoreVer) {
        s_cfg = st.cfg;
        ESP_LOGI(TAG, "config loaded, wifi ssid='%s'", s_cfg.wifiSsid);
    } else {
        ESP_LOGW(TAG, "config missing or version mismatch, using defaults");
    }
    nvs_close(h);
}

static void saveConfigLocked() {
    nvs_handle_t h;
    esp_err_t err = nvs_open("airnut", NVS_READWRITE, &h);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "nvs_open failed: %s", esp_err_to_name(err));
        return;
    }

    StoredConfig st{};
    st.magic = kStoreMagic;
    st.version = kStoreVer;
    st.cfg = s_cfg;

    err = nvs_set_blob(h, "cfg", &st, sizeof(st));
    if (err == ESP_OK) err = nvs_commit(h);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "nvs save failed: %s", esp_err_to_name(err));
    }
    nvs_close(h);
}

void stateInit() {
    s_lock = xSemaphoreCreateMutex();
    configASSERT(s_lock);

    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        nvs_flash_erase();
        nvs_flash_init();
    }

    s_bootUs = esp_timer_get_time();
    loadConfig();

    s_runtime.provisioned = (s_cfg.wifiSsid[0] != 0);
    s_runtime.apMode = !s_runtime.provisioned;
    copyStr(s_runtime.ip, sizeof(s_runtime.ip), "0.0.0.0");
}

AppConfig stateGetConfig() {
    lock();
    AppConfig c = s_cfg;
    unlock();
    return c;
}

void stateSaveConfig(const AppConfig& cfg) {
    lock();
    s_cfg = cfg;
    saveConfigLocked();
    unlock();
}

Settings stateGetSettings() {
    lock();
    Settings s = s_cfg.set;
    unlock();
    return s;
}

void stateSetSettings(const Settings& s) {
    lock();
    s_cfg.set = s;
    saveConfigLocked();
    unlock();
}

SensorData stateGetSensors() {
    lock();
    SensorData d = s_sensors;
    unlock();
    return d;
}

void stateSetSensors(const SensorData& d) {
    lock();
    s_sensors = d;
    unlock();
}

RuntimeState stateGetRuntime() {
    lock();
    RuntimeState r = s_runtime;
    unlock();
    return r;
}

void stateSetRuntime(const RuntimeState& r) {
    lock();
    s_runtime = r;
    unlock();
}

void statePatchWifi(bool connected, bool apMode, bool provisioned,
                    const char* ip, int rssi) {
    lock();
    s_runtime.wifiConnected = connected;
    s_runtime.apMode = apMode;
    s_runtime.provisioned = provisioned;
    s_runtime.rssi = rssi;
    if (ip) copyStr(s_runtime.ip, sizeof(s_runtime.ip), ip);
    unlock();
}

void statePatchMqtt(bool connected) {
    lock();
    s_runtime.mqttConnected = connected;
    unlock();
}

void statePatchProximity(bool proximity) {
    lock();
    s_runtime.proximity = proximity;
    unlock();
}

void statePatchPage(int page) {
    lock();
    s_runtime.page = page;
    unlock();
}

void statePatchGesture(const char* name) {
    lock();
    copyStr(s_runtime.lastGesture, sizeof(s_runtime.lastGesture),
            name ? name : "none");
    s_runtime.lastGestureMs = (uint32_t)(esp_timer_get_time() / 1000);
    unlock();
}

uint32_t stateUptimeSec() {
    return (uint32_t)((esp_timer_get_time() - s_bootUs) / 1000000);
}
