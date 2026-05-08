#pragma once

#include <Arduino.h>
#include <ESPAsyncWebServer.h>
#include <ArduinoJson.h>
#include <LittleFS.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/task.h>

extern AsyncWebSocket ws;

// Real-time snapshot pushed from the PID task every 2 s.
// Config values (kp, ki, kd, setpoint, …) are sent once on WS connect, not here.
struct ThermoState {
    double temp;
    double output;
    bool   autoMode;
    bool   sensorFault;
    bool   autoTuneRunning;
    bool   pidEnabled;
    bool   manualSsrOn;
    bool   ssrActive;
};

// Create the single-slot queue and start the WS tx task (call once in setup)
void wsTxTaskBegin();

// Push latest state from PID task — overwrites previous if tx task hasn't drained yet
void wsPushThermoState(const ThermoState& state);

void onEvent(AsyncWebSocket* server, AsyncWebSocketClient* client,
             AwsEventType type, void* arg, uint8_t* data, size_t len);

void handleWebSocketMessage(AsyncWebSocketClient* client, void* arg,
                            uint8_t* data, size_t len);
