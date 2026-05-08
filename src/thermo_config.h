#pragma once

#include <Arduino.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

struct ThermoConfig {
    double setpoint;
    double Kp;
    double Ki;
    double Kd;
    bool   autoMode;
    double manualOutput;   // 0-255, used when autoMode=false
    double tempOffset;     // sensor calibration offset in C
    double overshootComp;  // legacy fixed trim; dynamic prediction is preferred in AUTO
    double atNoiseBand;    // autotune noise band (C)
    double atOutputStep;   // autotune output step (0-255)
    int    atLookbackSec;  // autotune lookback window (seconds)
    int    ssrMinOnMs;     // clamp active SSR pulses to at least this ON duration
    int    ssrMaxOnMs;     // cap SSR ON duration within one cycle
    double ssrOnThreshold; // minimum PID output (0-255) before SSR is allowed ON
};

// Call once before any task starts. Mounts LittleFS and loads saved config.
void thermoConfig_init();

// Non-blocking snapshot; use in the PID task (timeout = 0).
// Returns false if mutex is briefly held by writer; caller should keep last values.
bool thermoConfig_get(ThermoConfig& out);

// Write one or more fields and persist to FS. Short blocking timeout (10 ms).
// Use from the event task or other non-real-time tasks only.
bool thermoConfig_set(const ThermoConfig& cfg);

// Non-blocking write — no FS save, timeout=0. Safe to call from the PID task.
bool thermoConfig_set_nb(const ThermoConfig& cfg);

// Flush current config to FS — call from a non-RT task after thermoConfig_set_nb().
void thermoConfig_persist();
