#include "web_server.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "board.h"
#include "cJSON.h"
#include "display.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "ha_mqtt.h"
#include "nvs_flash.h"
#include "sensors.h"
#include "state.h"
#include "wifi_mgr.h"

static const char* TAG = "web";

extern const uint8_t index_html_start[] asm("_binary_index_html_start");
extern const uint8_t index_html_end[]   asm("_binary_index_html_end");

static esp_err_t sendJson(httpd_req_t* req, cJSON* root, const char* status = "200 OK") {
    char* out = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    if (out == nullptr) {
        httpd_resp_send_500(req);
        return ESP_FAIL;
    }
    httpd_resp_set_status(req, status);
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_sendstr(req, out);
    free(out);
    return ESP_OK;
}

static cJSON* parseBody(httpd_req_t* req) {
    char buf[1024];
    int total = 0;
    int remaining = req->content_len;
    if (remaining <= 0 || remaining >= (int)sizeof(buf)) return nullptr;

    while (remaining > 0) {
        const int r = httpd_req_recv(req, buf + total, remaining);
        if (r <= 0) return nullptr;
        total += r;
        remaining -= r;
    }
    buf[total] = 0;
    return cJSON_Parse(buf);
}

static void readJson(httpd_req_t* req) {
    char buf[256];
    httpd_req_recv(req, buf, sizeof(buf));
}

static esp_err_t indexGet(httpd_req_t* req) {
    const size_t len = index_html_end - index_html_start;
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-cache");
    return httpd_resp_send(req, (const char*)index_html_start, len);
}

static esp_err_t stateGet(httpd_req_t* req) {
    const AppConfig cfg = stateGetConfig();
    const RuntimeState rt = stateGetRuntime();
    const Settings set = stateGetSettings();
    const SensorData d = stateGetSensors();

    cJSON* root = cJSON_CreateObject();
    cJSON_AddStringToObject(root, "model", boardModelName());
    cJSON_AddStringToObject(root, "chip", boardChipName());
    cJSON_AddStringToObject(root, "fw", AIRNUT_FW_VERSION);
    cJSON_AddNumberToObject(root, "uptime", stateUptimeSec());
    cJSON_AddBoolToObject(root, "hasPm", boardHasPmSensor());

    cJSON* wifi = cJSON_AddObjectToObject(root, "wifi");
    cJSON_AddBoolToObject(wifi, "connected", rt.wifiConnected);
    cJSON_AddBoolToObject(wifi, "ap", rt.apMode);
    cJSON_AddBoolToObject(wifi, "provisioned", rt.provisioned);
    cJSON_AddStringToObject(wifi, "ssid", cfg.wifiSsid);
    cJSON_AddStringToObject(wifi, "ip", rt.ip);
    cJSON_AddNumberToObject(wifi, "rssi", rt.rssi);
    cJSON_AddStringToObject(wifi, "apSsid", wifiApSsid());

    cJSON* mqtt = cJSON_AddObjectToObject(root, "mqtt");
    cJSON_AddBoolToObject(mqtt, "connected", rt.mqttConnected);
    cJSON_AddBoolToObject(mqtt, "enabled", cfg.mqttEnable);
    cJSON_AddStringToObject(mqtt, "host", cfg.mqttHost);
    cJSON_AddNumberToObject(mqtt, "port", cfg.mqttPort);
    cJSON_AddStringToObject(mqtt, "user", cfg.mqttUser);

    cJSON* sensors = cJSON_AddObjectToObject(root, "sensors");
    cJSON_AddBoolToObject(sensors, "tempOk", d.tempOk);
    cJSON_AddBoolToObject(sensors, "humOk", d.humOk);
    cJSON_AddBoolToObject(sensors, "co2Ok", d.co2Ok);
    cJSON_AddBoolToObject(sensors, "pmOk", d.pmOk);
    cJSON_AddBoolToObject(sensors, "battOk", d.battOk);
    cJSON_AddNumberToObject(sensors, "temp", d.tempC);
    cJSON_AddNumberToObject(sensors, "hum", d.rh);
    cJSON_AddNumberToObject(sensors, "co2", d.co2);
    cJSON_AddNumberToObject(sensors, "pm1", d.pm1);
    cJSON_AddNumberToObject(sensors, "pm25", d.pm25);
    cJSON_AddNumberToObject(sensors, "pm10", d.pm10);
    cJSON_AddNumberToObject(sensors, "battV", d.battV);
    cJSON_AddNumberToObject(sensors, "batt", d.battPct);
    cJSON_AddNumberToObject(sensors, "age", d.updatedMs ?
        (double)((esp_timer_get_time() / 1000) - d.updatedMs) : -1);

    cJSON* settings = cJSON_AddObjectToObject(root, "settings");
    cJSON_AddNumberToObject(settings, "brightness", set.brightness);
    cJSON_AddBoolToObject(settings, "autoCycle", set.autoCycle);
    cJSON_AddNumberToObject(settings, "cycleSec", set.cycleSec);
    cJSON_AddBoolToObject(settings, "proxWake", set.proxWake);
    cJSON_AddNumberToObject(settings, "proxSens", set.proxSens);
    cJSON_AddNumberToObject(settings, "proxHoldSec", set.proxHoldSec);
    cJSON_AddBoolToObject(settings, "gestureEnabled", set.gestureEnabled);
    cJSON_AddBoolToObject(settings, "gestureInvert", set.gestureInvert);
    cJSON_AddNumberToObject(settings, "tempOffset", set.tempOffset);
    cJSON_AddNumberToObject(settings, "humOffset", set.humOffset);
    cJSON_AddNumberToObject(settings, "pmOffset", set.pmOffset);

    cJSON* live = cJSON_AddObjectToObject(root, "rt");
    cJSON_AddNumberToObject(live, "page", rt.page);
    cJSON_AddBoolToObject(live, "proximity", rt.proximity);
    cJSON_AddStringToObject(live, "gesture", rt.lastGesture);
    cJSON_AddNumberToObject(live, "gestureMs", rt.lastGestureMs);

    return sendJson(req, root);
}

static esp_err_t scanGet(httpd_req_t* req) {
    static WifiApInfo aps[24];
    const int n = wifiScan(aps, 24);

    cJSON* root = cJSON_CreateObject();
    cJSON* arr = cJSON_AddArrayToObject(root, "aps");
    for (int i = 0; i < n; ++i) {
        cJSON* o = cJSON_CreateObject();
        cJSON_AddStringToObject(o, "ssid", aps[i].ssid);
        cJSON_AddNumberToObject(o, "rssi", aps[i].rssi);
        cJSON_AddNumberToObject(o, "auth", aps[i].auth);
        cJSON_AddNumberToObject(o, "ch", aps[i].channel);
        cJSON_AddStringToObject(o, "band", aps[i].is5g ? "5G" : "2.4G");
        cJSON_AddItemToArray(arr, o);
    }
    return sendJson(req, root);
}

static esp_err_t wifiPost(httpd_req_t* req) {
    cJSON* body = parseBody(req);
    if (!body) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "bad json");
        return ESP_FAIL;
    }

    const cJSON* ssid = cJSON_GetObjectItemCaseSensitive(body, "ssid");
    const cJSON* pass = cJSON_GetObjectItemCaseSensitive(body, "pass");
    if (!cJSON_IsString(ssid) || ssid->valuestring[0] == 0) {
        cJSON_Delete(body);
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "ssid required");
        return ESP_FAIL;
    }

    const bool ok = wifiConnect(ssid->valuestring,
                                cJSON_IsString(pass) ? pass->valuestring : "",
                                20000);
    cJSON_Delete(body);

    cJSON* root = cJSON_CreateObject();
    cJSON_AddBoolToObject(root, "ok", ok);
    if (!ok) cJSON_AddStringToObject(root, "error", "connect failed");
    return sendJson(req, root, ok ? "200 OK" : "400 Bad Request");
}

static bool jsonGetBool(const cJSON* o, const char* key, bool def) {
    const cJSON* v = cJSON_GetObjectItemCaseSensitive(o, key);
    if (cJSON_IsBool(v)) return v->valueint != 0;
    return def;
}

static double jsonGetNumber(const cJSON* o, const char* key, double def) {
    const cJSON* v = cJSON_GetObjectItemCaseSensitive(o, key);
    if (cJSON_IsNumber(v)) return v->valuedouble;
    return def;
}

static esp_err_t settingsPost(httpd_req_t* req) {
    cJSON* body = parseBody(req);
    if (!body) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "bad json");
        return ESP_FAIL;
    }

    Settings s = stateGetSettings();
    s.brightness = (uint8_t)jsonGetNumber(body, "brightness", s.brightness);
    s.autoCycle = jsonGetBool(body, "autoCycle", s.autoCycle);
    s.cycleSec = (uint16_t)jsonGetNumber(body, "cycleSec", s.cycleSec);
    s.proxWake = jsonGetBool(body, "proxWake", s.proxWake);
    s.proxSens = (uint8_t)jsonGetNumber(body, "proxSens", s.proxSens);
    s.proxHoldSec = (uint16_t)jsonGetNumber(body, "proxHoldSec", s.proxHoldSec);
    s.gestureEnabled = jsonGetBool(body, "gestureEnabled", s.gestureEnabled);
    s.gestureInvert = jsonGetBool(body, "gestureInvert", s.gestureInvert);
    s.tempOffset = (float)jsonGetNumber(body, "tempOffset", s.tempOffset);
    s.humOffset = (float)jsonGetNumber(body, "humOffset", s.humOffset);
    s.pmOffset = (int)jsonGetNumber(body, "pmOffset", s.pmOffset);

    if (s.brightness > 15) s.brightness = 15;
    if (s.cycleSec < 2) s.cycleSec = 2;
    if (s.cycleSec > 60) s.cycleSec = 60;
    if (s.proxSens > 2) s.proxSens = 2;
    if (s.proxHoldSec < 5) s.proxHoldSec = 5;
    if (s.proxHoldSec > 600) s.proxHoldSec = 600;
    if (s.tempOffset < -10) s.tempOffset = -10;
    if (s.tempOffset > 10) s.tempOffset = 10;
    if (s.humOffset < -30) s.humOffset = -30;
    if (s.humOffset > 30) s.humOffset = 30;
    if (s.pmOffset < -100) s.pmOffset = -100;
    if (s.pmOffset > 100) s.pmOffset = 100;

    stateSetSettings(s);
    displayWake();     // preview the new brightness / layout immediately
    cJSON_Delete(body);

    cJSON* root = cJSON_CreateObject();
    cJSON_AddBoolToObject(root, "ok", true);
    return sendJson(req, root);
}

static esp_err_t calibPost(httpd_req_t* req) {
    cJSON* body = parseBody(req);
    if (!body) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "bad json");
        return ESP_FAIL;
    }
    const cJSON* type = cJSON_GetObjectItemCaseSensitive(body, "type");
    const char* t = cJSON_IsString(type) ? type->valuestring : "";

    cJSON* root = cJSON_CreateObject();
    if (strcmp(t, "co2") == 0) {
        const bool ok = sensorsCo2Zero();
        cJSON_AddBoolToObject(root, "ok", ok);
        cJSON_AddStringToObject(root, "msg",
                                ok ? "CO2 zero calibration sent" : "S8 did not answer");
    } else if (strcmp(t, "pm") == 0) {
        const SensorData d = stateGetSensors();
        Settings s = stateGetSettings();
        s.pmOffset -= d.pm25;          // current reading becomes zero baseline
        if (s.pmOffset < -100) s.pmOffset = -100;
        stateSetSettings(s);
        cJSON_AddBoolToObject(root, "ok", true);
        cJSON_AddStringToObject(root, "msg", "PM baseline applied");
    } else if (strcmp(t, "offsets") == 0) {
        Settings s = stateGetSettings();
        s.tempOffset = 0;
        s.humOffset = 0;
        s.pmOffset = 0;
        stateSetSettings(s);
        cJSON_AddBoolToObject(root, "ok", true);
        cJSON_AddStringToObject(root, "msg", "offsets cleared");
    } else {
        cJSON_AddBoolToObject(root, "ok", false);
        cJSON_AddStringToObject(root, "msg", "unknown calibration");
    }
    cJSON_Delete(body);
    return sendJson(req, root);
}

static esp_err_t modePost(httpd_req_t* req) {
    cJSON* body = parseBody(req);
    if (!body) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "bad json");
        return ESP_FAIL;
    }
    const bool ap = jsonGetBool(body, "ap", true);
    cJSON_Delete(body);

    const bool ok = wifiSetAp(ap);
    cJSON* root = cJSON_CreateObject();
    cJSON_AddBoolToObject(root, "ok", ok);
    return sendJson(req, root, ok ? "200 OK" : "400 Bad Request");
}

static esp_err_t forgetPost(httpd_req_t* req) {
    readJson(req);
    wifiForget();

    cJSON* root = cJSON_CreateObject();
    cJSON_AddBoolToObject(root, "ok", true);
    cJSON_AddStringToObject(root, "apSsid", wifiApSsid());
    return sendJson(req, root);
}

static esp_err_t pagePost(httpd_req_t* req) {
    cJSON* body = parseBody(req);
    if (!body) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "bad json");
        return ESP_FAIL;
    }
    const int page = (int)jsonGetNumber(body, "page", 0);
    cJSON_Delete(body);
    displaySetPage(page);

    cJSON* root = cJSON_CreateObject();
    cJSON_AddBoolToObject(root, "ok", true);
    return sendJson(req, root);
}

static void restartTimerCb(void*) {
    esp_restart();
}

static void scheduleRestart(uint32_t delayMs) {
    esp_timer_handle_t t = nullptr;
    esp_timer_create_args_t args = {};
    args.callback = restartTimerCb;
    args.name = "restart";
    if (esp_timer_create(&args, &t) == ESP_OK) {
        esp_timer_start_once(t, (uint64_t)delayMs * 1000);
    }
}

static esp_err_t rebootPost(httpd_req_t* req) {
    readJson(req);
    cJSON* root = cJSON_CreateObject();
    cJSON_AddBoolToObject(root, "ok", true);
    sendJson(req, root);
    scheduleRestart(400);
    return ESP_OK;
}

static esp_err_t factoryPost(httpd_req_t* req) {
    readJson(req);
    cJSON* root = cJSON_CreateObject();
    cJSON_AddBoolToObject(root, "ok", true);
    sendJson(req, root);
    vTaskDelay(pdMS_TO_TICKS(200));
    nvs_flash_erase();
    scheduleRestart(300);
    return ESP_OK;
}

static esp_err_t mqttPost(httpd_req_t* req) {
    cJSON* body = parseBody(req);
    if (!body) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "bad json");
        return ESP_FAIL;
    }

    AppConfig cfg = stateGetConfig();
    cfg.mqttEnable = jsonGetBool(body, "enable", cfg.mqttEnable);
    cfg.mqttPort = (uint16_t)jsonGetNumber(body, "port", cfg.mqttPort);
    if (cfg.mqttPort == 0) cfg.mqttPort = 1883;
    const cJSON* host = cJSON_GetObjectItemCaseSensitive(body, "host");
    const cJSON* user = cJSON_GetObjectItemCaseSensitive(body, "user");
    const cJSON* pass = cJSON_GetObjectItemCaseSensitive(body, "pass");
    if (cJSON_IsString(host)) snprintf(cfg.mqttHost, sizeof(cfg.mqttHost), "%s", host->valuestring);
    if (cJSON_IsString(user)) snprintf(cfg.mqttUser, sizeof(cfg.mqttUser), "%s", user->valuestring);
    if (cJSON_IsString(pass)) snprintf(cfg.mqttPass, sizeof(cfg.mqttPass), "%s", pass->valuestring);
    stateSaveConfig(cfg);
    cJSON_Delete(body);

    haMqttRestart();

    cJSON* root = cJSON_CreateObject();
    cJSON_AddBoolToObject(root, "ok", true);
    return sendJson(req, root);
}

static void addRoute(httpd_handle_t server, const char* uri, httpd_method_t method,
                     esp_err_t (*handler)(httpd_req_t*)) {
    httpd_uri_t route = {};
    route.uri = uri;
    route.method = method;
    route.handler = handler;
    route.user_ctx = nullptr;
    httpd_register_uri_handler(server, &route);
}

void webServerInit() {
    httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
    cfg.max_uri_handlers = 24;
    cfg.stack_size = 8192;
    cfg.lru_purge_enable = true;

    httpd_handle_t server = nullptr;
    if (httpd_start(&server, &cfg) != ESP_OK) {
        ESP_LOGE(TAG, "httpd start failed");
        return;
    }

    addRoute(server, "/",             HTTP_GET,  indexGet);
    addRoute(server, "/api/state",    HTTP_GET,  stateGet);
    addRoute(server, "/api/scan",     HTTP_GET,  scanGet);
    addRoute(server, "/api/wifi",     HTTP_POST, wifiPost);
    addRoute(server, "/api/settings", HTTP_POST, settingsPost);
    addRoute(server, "/api/calib",    HTTP_POST, calibPost);
    addRoute(server, "/api/mode",     HTTP_POST, modePost);
    addRoute(server, "/api/page",     HTTP_POST, pagePost);
    addRoute(server, "/api/mqtt",     HTTP_POST, mqttPost);
    addRoute(server, "/api/forget",   HTTP_POST, forgetPost);
    addRoute(server, "/api/reboot",   HTTP_POST, rebootPost);
    addRoute(server, "/api/factory",  HTTP_POST, factoryPost);

    ESP_LOGI(TAG, "web UI on http://airnut.local");
}
