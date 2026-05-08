#ifndef ESP32_WEBSOCKET_H
#define ESP32_WEBSOCKET_H

#include <Arduino.h>
#include <LittleFS.h>
#include <WiFi.h>
#include "ESPAsyncWebServer.h"
#include "AsyncWebSocket.h"
#include <ArduinoJson.h>
#include "TimerSW.h"
#include "socket_function.h"

extern int   status;
extern bool  wifiStarted;
extern bool  setup_web_server_started;
extern TimerSW Timer_WIFIreconnect;

void setup_web_server_with_AP();
void setup_web_server_with_STA();
void cleanClients();
void initWebSocket();
void initWiFi_AP();
void initWiFi_STA();
void start_wifi_session();

String processor(const String& var);
void   onRootRequest(AsyncWebServerRequest* request);
void   initWebServer();

#endif // ESP32_WEBSOCKET_H
