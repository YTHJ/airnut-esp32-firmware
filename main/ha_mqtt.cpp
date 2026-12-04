#include "ha_mqtt.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "board.h"
#include "cJSON.h"
#include "display.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "mqtt_client.h"
#include "nvs_flash.h"
#include "sensors.h"
#include "state.h"

static const char* TAG = "mqtt";

static esp_mqtt_client_handle_t s_client = nullptr;
static bool s_connected = false;
static bool s_taskStarted = false;
static char s_id[16] = {0};
static char s_node[48] = {0};
static char s_uri[128] = {0};
static char s_topicState[64] = {0};
static char s_topicAvail[64] = {0};
static char s_topicGesture[64] = {0};
static char s_topicProx[64] = {0};

static void publish(const char* topic, const char* payload, bool retain) {
    if (s_client == nullptr || !s_connected) return;
    esp_mqtt_client_publish(s_client, topic, payload, 0, 0, retain ? 1 : 0);
}

static void addDevice(cJSON* cfg) {
    cJSON* dev = cJSON_AddObjectToObject(cfg, "dev");
    cJSON* ids = cJSON_AddArrayToObject(dev, "ids");
    cJSON_AddItemToArray(ids, cJSON_CreateString(s_node));
    char name[48];
    snprintf(name, sizeof(name), "空气果 %s", boardModelName());
    cJSON_AddStringToObject(dev, "name", name);
    cJSON_AddStringToObject(dev, "mf", "DIY / AI generated");
    char model[48];
    snprintf(model, sizeof(model), "Airnut %s (%s)", boardModelName(), boardChipName());
    cJSON_AddStringToObject(dev, "mdl", model);
    cJSON_AddStringToObject(dev, "sw", AIRNUT_FW_VERSION);
}

static void publishConfig(const char* component, const char* object, cJSON* cfg) {
    addDevice(cfg);

    char topic[128];
    snprintf(topic, sizeof(topic), "homeassistant/%s/%s_%s/config",
             component, s_node, object);
    char* payload = cJSON_PrintUnformatted(cfg);
    if (payload) {
        publish(topic, payload, true);
        free(payload);
    }
    cJSON_Delete(cfg);
}

static cJSON* sensorCfg(const char* name, const char* uniq, const char* unit,
                        const char* devClass, const char* valuePath) {
    cJSON* cfg = cJSON_CreateObject();
    cJSON_AddStringToObject(cfg, "name", name);
    cJSON_AddStringToObject(cfg, "uniq_id", uniq);
    cJSON_AddStringToObject(cfg, "stat_t", s_topicState);
    cJSON_AddStringToObject(cfg, "avty_t", s_topicAvail);
    char tpl[64];
    snprintf(tpl, sizeof(tpl), "{{ value_json.%s }}", valuePath);
    cJSON_AddStringToObject(cfg, "val_tpl", tpl);
    if (unit && unit[0]) cJSON_AddStringToObject(cfg, "unit_of_meas", unit);
    if (devClass && devClass[0]) cJSON_AddStringToObject(cfg, "dev_cla", devClass);
    cJSON_AddStringToObject(cfg, "stat_cla", "measurement");
    return cfg;
}

static void publishDiscovery() {
    char uniq[64];

    snprintf(uniq, sizeof(uniq), "%s_temp", s_node);
    publishConfig("sensor", "temp", sensorCfg("温度", uniq, "°C", "temperature", "temp"));

    snprintf(uniq, sizeof(uniq), "%s_hum", s_node);
    publishConfig("sensor", "hum", sensorCfg("湿度", uniq, "%", "humidity", "hum"));

    snprintf(uniq, sizeof(uniq), "%s_co2", s_node);
    publishConfig("sensor", "co2", sensorCfg("CO2", uniq, "ppm", "carbon_dioxide", "co2"));

    snprintf(uniq, sizeof(uniq), "%s_pm25", s_node);
    if (boardHasPmSensor()) {
        publishConfig("sensor", "pm25", sensorCfg("PM2.5", uniq, "µg/m³", "pm25", "pm25"));

        snprintf(uniq, sizeof(uniq), "%s_pm10", s_node);
        publishConfig("sensor", "pm10", sensorCfg("PM10", uniq, "µg/m³", "pm10", "pm10"));
    }

    snprintf(uniq, sizeof(uniq), "%s_batt", s_node);
    publishConfig("sensor", "batt", sensorCfg("电量", uniq, "%", "battery", "batt"));

    snprintf(uniq, sizeof(uniq), "%s_rssi", s_node);
    cJSON* rssi = sensorCfg("WiFi 信号", uniq, "dBm", "signal_strength", "rssi");
    cJSON_AddStringToObject(rssi, "ent_cat", "diagnostic");
    publishConfig("sensor", "rssi", rssi);

    // proximity (binary_sensor)
    {
        cJSON* cfg = cJSON_CreateObject();
        cJSON_AddStringToObject(cfg, "name", "有人接近");
        snprintf(uniq, sizeof(uniq), "%s_prox", s_node);
        cJSON_AddStringToObject(cfg, "uniq_id", uniq);
        cJSON_AddStringToObject(cfg, "stat_t", s_topicProx);
        cJSON_AddStringToObject(cfg, "avty_t", s_topicAvail);
        cJSON_AddStringToObject(cfg, "dev_cla", "occupancy");
        publishConfig("binary_sensor", "prox", cfg);
    }

    // last gesture
    {
        cJSON* cfg = cJSON_CreateObject();
        cJSON_AddStringToObject(cfg, "name", "最近手势");
        snprintf(uniq, sizeof(uniq), "%s_gesture", s_node);
        cJSON_AddStringToObject(cfg, "uniq_id", uniq);
        cJSON_AddStringToObject(cfg, "stat_t", s_topicGesture);
        cJSON_AddStringToObject(cfg, "avty_t", s_topicAvail);
        cJSON_AddStringToObject(cfg, "ic", "mdi:gesture-swipe");
        publishConfig("sensor", "gesture", cfg);
    }

    // brightness (number)
    {
        cJSON* cfg = cJSON_CreateObject();
        cJSON_AddStringToObject(cfg, "name", "点阵亮度");
        snprintf(uniq, sizeof(uniq), "%s_bright", s_node);
        cJSON_AddStringToObject(cfg, "uniq_id", uniq);
        cJSON_AddStringToObject(cfg, "stat_t", s_topicState);
        cJSON_AddStringToObject(cfg, "val_tpl", "{{ value_json.brightness }}");
        char cmd[64];
        snprintf(cmd, sizeof(cmd), "airnut/%s/set/brightness", s_id);
        cJSON_AddStringToObject(cfg, "cmd_t", cmd);
        cJSON_AddStringToObject(cfg, "avty_t", s_topicAvail);
        cJSON_AddNumberToObject(cfg, "min", 0);
        cJSON_AddNumberToObject(cfg, "max", 15);
        cJSON_AddNumberToObject(cfg, "step", 1);
        cJSON_AddStringToObject(cfg, "mode", "slider");
        publishConfig("number", "bright", cfg);
    }

    // proximity wake (switch)
    {
        cJSON* cfg = cJSON_CreateObject();
        cJSON_AddStringToObject(cfg, "name", "接近唤醒");
        snprintf(uniq, sizeof(uniq), "%s_proxwake", s_node);
        cJSON_AddStringToObject(cfg, "uniq_id", uniq);
        cJSON_AddStringToObject(cfg, "stat_t", s_topicState);
        cJSON_AddStringToObject(cfg, "val_tpl", "{{ 'ON' if value_json.proxWake else 'OFF' }}");
        char cmd[64];
        snprintf(cmd, sizeof(cmd), "airnut/%s/set/prox", s_id);
        cJSON_AddStringToObject(cfg, "cmd_t", cmd);
        cJSON_AddStringToObject(cfg, "avty_t", s_topicAvail);
        publishConfig("switch", "proxwake", cfg);
    }

    // buttons
    struct Btn { const char* name; const char* obj; const char* id; };
    const Btn btns[] = {
        {"CO2 零点校准", "co2cal", "co2cal"},
        {"PM2.5 校准", "pmcal", "pmcal"},
        {"重启设备", "reboot", "reboot"},
        {"恢复出厂", "factory", "factory"},
    };
    for (const auto& b : btns) {
        cJSON* cfg = cJSON_CreateObject();
        cJSON_AddStringToObject(cfg, "name", b.name);
        snprintf(uniq, sizeof(uniq), "%s_%s", s_node, b.id);
        cJSON_AddStringToObject(cfg, "uniq_id", uniq);
        char cmd[64];
        snprintf(cmd, sizeof(cmd), "airnut/%s/btn/%s", s_id, b.id);
        cJSON_AddStringToObject(cfg, "cmd_t", cmd);
        cJSON_AddStringToObject(cfg, "pl_prs", "PRESS");
        cJSON_AddStringToObject(cfg, "avty_t", s_topicAvail);
        publishConfig("button", b.id, cfg);
    }
}

static void publishState() {
    if (!s_connected) return;

    const Settings set = stateGetSettings();
    const SensorData d = stateGetSensors();
    const RuntimeState rt = stateGetRuntime();

    cJSON* o = cJSON_CreateObject();
    cJSON_AddNumberToObject(o, "temp", d.tempC);
    cJSON_AddNumberToObject(o, "hum", d.rh);
    cJSON_AddNumberToObject(o, "co2", d.co2);
    cJSON_AddNumberToObject(o, "pm1", d.pm1);
    cJSON_AddNumberToObject(o, "pm25", d.pm25);
    cJSON_AddNumberToObject(o, "pm10", d.pm10);
    cJSON_AddNumberToObject(o, "batt", d.battPct);
    cJSON_AddNumberToObject(o, "battV", d.battV);
    cJSON_AddNumberToObject(o, "rssi", rt.rssi);
    cJSON_AddNumberToObject(o, "brightness", set.brightness);
    cJSON_AddBoolToObject(o, "proxWake", set.proxWake);
    cJSON_AddBoolToObject(o, "prox", rt.proximity);
    cJSON_AddNumberToObject(o, "page", rt.page);

    char* payload = cJSON_PrintUnformatted(o);
    cJSON_Delete(o);
    if (payload) {
        publish(s_topicState, payload, true);
        free(payload);
    }

    // Publish every tick as retained so HA learns the initial state too.
    publish(s_topicProx, rt.proximity ? "ON" : "OFF", true);
}

static void scheduleRestart(uint32_t delayMs) {
    static esp_timer_handle_t timer = nullptr;
    if (timer == nullptr) {
        esp_timer_create_args_t args = {};
        args.callback = [](void*) { esp_restart(); };
        args.name = "mqtt-restart";
        if (esp_timer_create(&args, &timer) != ESP_OK) return;
    }
    esp_timer_start_once(timer, (uint64_t)delayMs * 1000);
}

static void handleCommand(const char* topic, const char* data, int dataLen) {
    char val[64] = {0};
    if (dataLen >= (int)sizeof(val)) dataLen = sizeof(val) - 1;
    memcpy(val, data, dataLen);
    val[dataLen] = 0;

    if (strstr(topic, "/set/brightness")) {
        Settings s = stateGetSettings();
        int b = atoi(val);
        if (b < 0) b = 0;
        if (b > 15) b = 15;
        s.brightness = (uint8_t)b;
        stateSetSettings(s);
        publishState();
    } else if (strstr(topic, "/set/prox")) {
        Settings s = stateGetSettings();
        s.proxWake = (strcmp(val, "ON") == 0);
        stateSetSettings(s);
        publishState();
    } else if (strstr(topic, "/set/page")) {
        displaySetPage(atoi(val));
    } else if (strstr(topic, "/btn/co2cal")) {
        sensorsCo2Zero();
    } else if (strstr(topic, "/btn/pmcal")) {
        const SensorData d = stateGetSensors();
        Settings s = stateGetSettings();
        s.pmOffset -= d.pm25;
        if (s.pmOffset < -100) s.pmOffset = -100;
        stateSetSettings(s);
    } else if (strstr(topic, "/btn/reboot")) {
        scheduleRestart(300);
    } else if (strstr(topic, "/btn/factory")) {
        nvs_flash_erase();
        scheduleRestart(300);
    }
}

static void mqttEventHandler(void*, esp_event_base_t, int32_t id, void* data) {
    auto* ev = (esp_mqtt_event_handle_t)data;
    switch ((esp_mqtt_event_id_t)id) {
        case MQTT_EVENT_CONNECTED: {
            s_connected = true;
            statePatchMqtt(true);
            publish(s_topicAvail, "online", true);
            publishDiscovery();
            char sub[64];
            snprintf(sub, sizeof(sub), "airnut/%s/set/#", s_id);
            esp_mqtt_client_subscribe(s_client, sub, 0);
            snprintf(sub, sizeof(sub), "airnut/%s/btn/#", s_id);
            esp_mqtt_client_subscribe(s_client, sub, 0);
            publishState();
            ESP_LOGI(TAG, "MQTT connected");
            break;
        }
        case MQTT_EVENT_DISCONNECTED:
            s_connected = false;
            statePatchMqtt(false);
            ESP_LOGW(TAG, "MQTT disconnected");
            break;
        case MQTT_EVENT_DATA: {
            char topic[96] = {0};
            const int n = ev->topic_len < (int)sizeof(topic) - 1
                              ? ev->topic_len : (int)sizeof(topic) - 1;
            memcpy(topic, ev->topic, n);
            topic[n] = 0;
            handleCommand(topic, ev->data, ev->data_len);
            break;
        }
        default:
            break;
    }
}

static void mqttTask(void*) {
    for (;;) {
        publishState();
        vTaskDelay(pdMS_TO_TICKS(5000));
    }
}

void haMqttInit() {
    const AppConfig cfg = stateGetConfig();
    if (!cfg.mqttEnable || cfg.mqttHost[0] == 0) {
        ESP_LOGI(TAG, "MQTT disabled");
        return;
    }

    boardDeviceId(s_id, sizeof(s_id));
    snprintf(s_node, sizeof(s_node), "airnut_%s", s_id);
    snprintf(s_topicState, sizeof(s_topicState), "airnut/%s/state", s_id);
    snprintf(s_topicAvail, sizeof(s_topicAvail), "airnut/%s/availability", s_id);
    snprintf(s_topicGesture, sizeof(s_topicGesture), "airnut/%s/gesture", s_id);
    snprintf(s_topicProx, sizeof(s_topicProx), "airnut/%s/prox", s_id);
    snprintf(s_uri, sizeof(s_uri), "mqtt://%s:%d", cfg.mqttHost, (int)cfg.mqttPort);

    esp_mqtt_client_config_t c = {};
    c.broker.address.uri = s_uri;
    c.credentials.client_id = s_node;
    if (cfg.mqttUser[0]) c.credentials.username = cfg.mqttUser;
    if (cfg.mqttPass[0]) c.credentials.authentication.password = cfg.mqttPass;
    c.session.keepalive = 30;
    c.session.last_will.topic = s_topicAvail;
    c.session.last_will.msg = "offline";
    c.session.last_will.msg_len = 7;
    c.session.last_will.qos = 0;
    c.session.last_will.retain = 1;
    c.network.reconnect_timeout_ms = 5000;

    s_client = esp_mqtt_client_init(&c);
    if (s_client == nullptr) {
        ESP_LOGE(TAG, "mqtt init failed");
        return;
    }
    esp_mqtt_client_register_event(s_client, MQTT_EVENT_ANY, mqttEventHandler, nullptr);
    esp_mqtt_client_start(s_client);

    if (!s_taskStarted) {
        s_taskStarted = true;
        xTaskCreatePinnedToCore(mqttTask, "mqtt", 5120, nullptr, 3, nullptr, 0);
    }
    ESP_LOGI(TAG, "MQTT -> %s", s_uri);
}

void haMqttRestart() {
    if (s_client) {
        esp_mqtt_client_stop(s_client);
        esp_mqtt_client_destroy(s_client);
        s_client = nullptr;
        s_connected = false;
        statePatchMqtt(false);
    }
    haMqttInit();
}

void haMqttPublishGesture(const char* name) {
    if (!s_connected) return;
    publish(s_topicGesture, name, true);
}

void haMqttPublishNow() {
    publishState();
}
