#pragma once

#include <stdbool.h>
#include <stdint.h>

struct WifiApInfo {
    char    ssid[33];
    int8_t  rssi;
    uint8_t auth;      // wifi_auth_mode_t
    uint8_t channel;
    bool    is5g;
};

void wifiInit();
void wifiStart();

// Blocking station connect used by the provisioning page.
bool wifiConnect(const char* ssid, const char* pass, int timeoutMs);

// Blocking scan, returns number of APs written (max 24).
int wifiScan(WifiApInfo* out, int max);

bool wifiSetAp(bool enabled);
bool wifiIsProvisioned();
void wifiForget();

const char* wifiApSsid();
