#include "wifi_config.h"
#include <LittleFS.h>
#include <ArduinoJson.h>

#define WIFI_CFG_PATH "/wifi_config.json"

static const WifiConfig k_defaults = {
    "DeepNet",       // ssid
    "dynamicocean093",       // password
    false,    // ap_mode
    "",       // ap_password
    "",       // bssid
    "0000"   // web_password
};

static WifiConfig g_cfg = k_defaults;

static void loadFromFS() {
    File f = LittleFS.open(WIFI_CFG_PATH);
    if (!f) {
        Serial.println("[wifi_cfg] not found, using defaults");
        return;
    }
    StaticJsonDocument<512> doc;
    DeserializationError err = deserializeJson(doc, f);
    f.close();
    if (err) {
        Serial.printf("[wifi_cfg] parse error: %s, using defaults\n", err.c_str());
        return;
    }
    strlcpy(g_cfg.ssid,         doc["ssid"]    | k_defaults.ssid,         sizeof(g_cfg.ssid));
    strlcpy(g_cfg.password,     doc["pass"]    | k_defaults.password,     sizeof(g_cfg.password));
    g_cfg.ap_mode =             doc["ap"]      | k_defaults.ap_mode;
    strlcpy(g_cfg.ap_password,  doc["apPass"]  | k_defaults.ap_password,  sizeof(g_cfg.ap_password));
    strlcpy(g_cfg.bssid,        doc["bssid"]   | k_defaults.bssid,        sizeof(g_cfg.bssid));
    strlcpy(g_cfg.web_password, doc["webPass"] | k_defaults.web_password, sizeof(g_cfg.web_password));
    Serial.printf("[wifi_cfg] loaded: ssid=%s ap=%d\n", g_cfg.ssid, (int)g_cfg.ap_mode);
}

void wifiConfig_init() {
    loadFromFS();
}

WifiConfig wifiConfig_get() {
    return g_cfg;
}

bool wifiConfig_save(const WifiConfig& cfg) {
    g_cfg = cfg;

    StaticJsonDocument<512> doc;
    doc["ssid"]    = cfg.ssid;
    doc["pass"]    = cfg.password;
    doc["ap"]      = cfg.ap_mode;
    doc["apPass"]  = cfg.ap_password;
    doc["bssid"]   = cfg.bssid;
    doc["webPass"] = cfg.web_password;

    File f = LittleFS.open(WIFI_CFG_PATH, FILE_WRITE);
    if (!f) {
        Serial.println("[wifi_cfg] open for write failed");
        return false;
    }
    serializeJson(doc, f);
    f.close();
    Serial.printf("[wifi_cfg] saved: ssid=%s ap=%d\n", cfg.ssid, (int)cfg.ap_mode);
    return true;
}
