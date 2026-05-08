#include "universalEvent.h"
#include "thermo_config.h"
#include "pid_controller.h"
#include <Arduino.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

// Invoker IDs — future sources (WebSocket, MQTT) can push through the same path
// by calling processCommand() directly after parsing their own framing.
#define SRC_UART   0
#define SRC_WS     1
#define SRC_MQTT   2

static void printStatus() {
    ThermoConfig cfg;
    if (!thermoConfig_get(cfg)) {
        Serial.println("[ue] status: config busy");
        return;
    }
    Serial.printf("[ue] STATUS SP=%.1f KP=%.3f KI=%.3f KD=%.3f MODE=%s\n",
                  cfg.setpoint, cfg.Kp, cfg.Ki, cfg.Kd,
                  cfg.autoMode ? "AUTO" : "MANUAL");
    Serial.printf("[ue] AUTOTUNE=%s\n", pidAutoTuneIsRunning() ? "RUNNING" : "IDLE");
}

// Single command processor — shared by all invokers.
// key and val are already split; src identifies the origin for future logging.
static void processCommand(uint8_t src, const char* key, const char* val) {
    ThermoConfig cfg;
    if (!thermoConfig_get(cfg)) {
        Serial.println("[ue] config busy, command dropped");
        return;
    }

    bool changed = true;
    if      (strcasecmp(key, "SP")   == 0) cfg.setpoint = atof(val);
    else if (strcasecmp(key, "KP")   == 0) cfg.Kp       = atof(val);
    else if (strcasecmp(key, "KI")   == 0) cfg.Ki       = atof(val);
    else if (strcasecmp(key, "KD")   == 0) cfg.Kd       = atof(val);
    else if (strcasecmp(key, "MODE") == 0) cfg.autoMode  = (strcasecmp(val, "AUTO") == 0);
    else if (strcasecmp(key, "AUTOTUNE") == 0) {
        changed = false;
        if (strcasecmp(val, "START") == 0) {
            Serial.println(pidAutoTuneStart() ? "[ue] AUTOTUNE started" : "[ue] AUTOTUNE start failed");
        } else if (strcasecmp(val, "CANCEL") == 0) {
            pidAutoTuneCancel();
            Serial.println("[ue] AUTOTUNE canceled");
        } else {
            Serial.printf("[ue] bad AUTOTUNE value: %s\n", val);
        }
    } else { Serial.printf("[ue] unknown key: %s\n", key); changed = false; }

    if (changed) {
        if (thermoConfig_set(cfg)) {
            Serial.printf("[ue] src=%d %s=%s ok\n", src, key, val);
        } else {
            Serial.printf("[ue] src=%d %s=%s failed (mutex timeout)\n", src, key, val);
        }
    }
}

static void parseLine(uint8_t src, const char* line) {
    if (strcasecmp(line, "STATUS") == 0) { printStatus(); return; }

    const char* eq = strchr(line, '=');
    if (!eq || eq == line) return;

    char key[16] = {};
    char val[32] = {};
    size_t keyLen = (size_t)(eq - line);
    if (keyLen >= sizeof(key)) return;
    strncpy(key, line, keyLen);
    strlcpy(val, eq + 1, sizeof(val));

    processCommand(src, key, val);
}

static void universalEventTask(void* pvParameters) {
    (void)pvParameters;
    char buf[64];
    uint8_t pos = 0;

    for (;;) {
        while (Serial.available()) {
            char c = (char)Serial.read();
            if (c == '\n' || c == '\r') {
                if (pos > 0) {
                    buf[pos] = '\0';
                    parseLine(SRC_UART, buf);
                    pos = 0;
                }
            } else if (pos < (uint8_t)(sizeof(buf) - 1)) {
                buf[pos++] = c;
            }
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
}

void universalEvent_init() {
    xTaskCreatePinnedToCore(universalEventTask, "UE", 3072, nullptr, 1, nullptr, 0);
}
