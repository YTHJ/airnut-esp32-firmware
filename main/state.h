#pragma once

#include <stdint.h>
#include <stdbool.h>

#define AIRNUT_FW_VERSION "0.2.0"

// ---------------------------------------------------------------------------
// Persistent settings (web UI / HA adjustable)
// ---------------------------------------------------------------------------
struct Settings {
    uint8_t  brightness   = 8;      // 0..15
    bool     autoCycle    = true;   // cycle dot-matrix pages automatically
    uint16_t cycleSec     = 5;      // page dwell time
    bool     proxWake     = true;   // IR proximity wakes the panel
    uint8_t  proxSens     = 1;      // 0 low / 1 medium / 2 high
    uint16_t proxHoldSec  = 30;     // presence hold time reported to HA
    bool     gestureEnabled = true; // swipe to change page
    bool     gestureInvert  = false;// swap left/right
    float    tempOffset   = 0.0f;   // calibration offsets
    float    humOffset    = 0.0f;
    int      pmOffset     = 0;      // ug/m3, applied to PMS readings
};

// ---------------------------------------------------------------------------
// Latest sensor snapshot
// ---------------------------------------------------------------------------
struct SensorData {
    bool  tempOk = false;
    bool  humOk  = false;
    bool  co2Ok  = false;
    bool  pmOk   = false;
    bool  battOk = false;

    float tempC  = 0.0f;
    float rh     = 0.0f;
    int   co2    = 0;      // ppm
    int   pm1    = 0;      // ug/m3
    int   pm25   = 0;
    int   pm10   = 0;
    float battV  = 0.0f;
    int   battPct = 0;

    uint32_t updatedMs = 0;
};

// ---------------------------------------------------------------------------
// Volatile runtime state
// ---------------------------------------------------------------------------
struct RuntimeState {
    bool wifiConnected = false;
    bool apMode        = true;
    bool provisioned   = false;
    char ip[16]        = "0.0.0.0";
    int  rssi          = 0;

    bool mqttConnected = false;

    bool proximity     = false;
    int  page          = 0;
    char lastGesture[10] = "none";
    uint32_t lastGestureMs = 0;
};

// ---------------------------------------------------------------------------
// Everything persisted in NVS
// ---------------------------------------------------------------------------
struct AppConfig {
    Settings set;
    char     wifiSsid[33] = {0};
    char     wifiPass[65] = {0};

    bool     mqttEnable = false;
    char     mqttHost[64] = {0};
    uint16_t mqttPort = 1883;
    char     mqttUser[33] = {0};
    char     mqttPass[65] = {0};
};

void stateInit();

AppConfig stateGetConfig();
void      stateSaveConfig(const AppConfig& cfg);

Settings   stateGetSettings();
void       stateSetSettings(const Settings& s);

SensorData stateGetSensors();
void       stateSetSensors(const SensorData& d);

RuntimeState stateGetRuntime();
void         stateSetRuntime(const RuntimeState& r);

// Small helpers that take the lock only for one field group.
void statePatchWifi(bool connected, bool apMode, bool provisioned,
                    const char* ip, int rssi);
void statePatchMqtt(bool connected);
void statePatchProximity(bool proximity);
void statePatchPage(int page);
void statePatchGesture(const char* name);

uint32_t stateUptimeSec();
