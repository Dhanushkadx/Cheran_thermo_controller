#pragma once

#include <Arduino.h>

struct WifiConfig {
    char ssid[64];
    char password[64];
    bool ap_mode;
    char ap_password[64];
    char bssid[18];       // "AA:BB:CC:DD:EE:FF" or empty
    char web_password[32];
};

// Load wifi config from LittleFS.
// Requires LittleFS to already be mounted — call thermoConfig_init() first.
void wifiConfig_init();

WifiConfig wifiConfig_get();
bool       wifiConfig_save(const WifiConfig& cfg);
