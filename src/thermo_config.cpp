#include "thermo_config.h"
#include <LittleFS.h>
#include <ArduinoJson.h>

#define CFG_PATH "/thermo_config.json"

static const ThermoConfig k_defaults = {
    200.0, 2.0, 0.5, 1.0, true, 0.0, 0.0, 0.0,
    1.5, 40.0, 30,
    0, 2000, 0.0
};

static ThermoConfig       g_config = k_defaults;
static SemaphoreHandle_t  g_mutex  = nullptr;

// Saves a local copy — called outside the mutex so the PID task is never blocked
// during a filesystem write (which can take 10–50 ms).
static void saveToFS(const ThermoConfig& cfg) {
    StaticJsonDocument<384> doc;
    doc["sp"]     = cfg.setpoint;
    doc["kp"]     = cfg.Kp;
    doc["ki"]     = cfg.Ki;
    doc["kd"]     = cfg.Kd;
    doc["auto"]   = cfg.autoMode;
    doc["manOut"] = cfg.manualOutput;
    doc["offset"] = cfg.tempOffset;
    doc["ovComp"] = cfg.overshootComp;
    doc["atNb"]   = cfg.atNoiseBand;
    doc["atStep"] = cfg.atOutputStep;
    doc["atLb"]   = cfg.atLookbackSec;
    doc["ssrMin"] = cfg.ssrMinOnMs;
    doc["ssrMax"] = cfg.ssrMaxOnMs;
    doc["ssrTh"]  = cfg.ssrOnThreshold;

    File f = LittleFS.open(CFG_PATH, FILE_WRITE);
    if (!f) {
        Serial.println("[cfg] open for write failed");
        return;
    }
    serializeJson(doc, f);
    f.close();
    Serial.printf("[cfg] saved: SP=%.1f Kp=%.3f Ki=%.3f Kd=%.3f auto=%d offset=%.2f\n",
                  cfg.setpoint, cfg.Kp, cfg.Ki, cfg.Kd, (int)cfg.autoMode, cfg.tempOffset);
}

static void loadFromFS() {
    File f = LittleFS.open(CFG_PATH);
    if (!f) {
        Serial.println("[cfg] not found, using defaults");
        return;
    }
    StaticJsonDocument<384> doc;
    DeserializationError err = deserializeJson(doc, f);
    f.close();
    if (err) {
        Serial.printf("[cfg] parse error: %s, using defaults\n", err.c_str());
        return;
    }
    g_config.setpoint     = doc["sp"]     | k_defaults.setpoint;
    g_config.Kp           = doc["kp"]     | k_defaults.Kp;
    g_config.Ki           = doc["ki"]     | k_defaults.Ki;
    g_config.Kd           = doc["kd"]     | k_defaults.Kd;
    g_config.autoMode     = doc["auto"]   | k_defaults.autoMode;
    g_config.manualOutput = doc["manOut"] | k_defaults.manualOutput;
    g_config.tempOffset     = doc["offset"] | k_defaults.tempOffset;
    g_config.overshootComp  = doc["ovComp"] | k_defaults.overshootComp;
    g_config.atNoiseBand    = doc["atNb"]   | k_defaults.atNoiseBand;
    g_config.atOutputStep   = doc["atStep"] | k_defaults.atOutputStep;
    g_config.atLookbackSec  = doc["atLb"]   | k_defaults.atLookbackSec;
    g_config.ssrMinOnMs     = doc["ssrMin"] | k_defaults.ssrMinOnMs;
    g_config.ssrMaxOnMs     = doc["ssrMax"] | k_defaults.ssrMaxOnMs;
    g_config.ssrOnThreshold = doc["ssrTh"]  | k_defaults.ssrOnThreshold;
    Serial.printf("[cfg] loaded: SP=%.1f Kp=%.3f Ki=%.3f Kd=%.3f auto=%d offset=%.2f\n",
                  g_config.setpoint, g_config.Kp, g_config.Ki, g_config.Kd, (int)g_config.autoMode, g_config.tempOffset);
}

void thermoConfig_init() {
    g_mutex = xSemaphoreCreateMutex();

    if (!LittleFS.begin(true)) {
        Serial.println("[cfg] LittleFS mount failed");
        return;
    }
    loadFromFS();
}

bool thermoConfig_get(ThermoConfig& out) {
    if (xSemaphoreTake(g_mutex, 0) != pdTRUE) return false;
    out = g_config;
    xSemaphoreGive(g_mutex);
    return true;
}

// Non-blocking variant — for use from real-time tasks (timeout=0, no FS write).
// Returns false if mutex is held; caller should retry next tick.
// Call thermoConfig_persist() from a non-RT task afterwards to flush to FS.
bool thermoConfig_set_nb(const ThermoConfig& cfg) {
    if (xSemaphoreTake(g_mutex, 0) != pdTRUE) return false;
    g_config = cfg;
    xSemaphoreGive(g_mutex);
    return true;
}

// Flush current g_config to FS — call from a non-RT task after thermoConfig_set_nb().
void thermoConfig_persist() {
    ThermoConfig snapshot;
    if (xSemaphoreTake(g_mutex, pdMS_TO_TICKS(10)) != pdTRUE) return;
    snapshot = g_config;
    xSemaphoreGive(g_mutex);
    saveToFS(snapshot);
}

bool thermoConfig_set(const ThermoConfig& cfg) {
    // Hold mutex only long enough to copy the struct into shared memory.
    // FS write happens after release so the PID task is never blocked during I/O.
    if (xSemaphoreTake(g_mutex, pdMS_TO_TICKS(10)) != pdTRUE) return false;
    g_config = cfg;
    xSemaphoreGive(g_mutex);

    saveToFS(cfg);
    return true;
}
