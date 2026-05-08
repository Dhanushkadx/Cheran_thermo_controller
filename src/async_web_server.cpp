#include "async_web_server.h"
#include "wifi_config.h"
#include <time.h>

static bool wifiEventsRegistered = false;

TimerSW Timer_WIFIreconnect;
const char* http_username = "admin";
const char* http_password = "admin";

// Set your Static IP address (only used when CUSTOM_NETWORK_CONFIG is defined)
IPAddress local_IP(10, 0, 0, 100);
IPAddress gateway(10, 0, 0, 1);
IPAddress subnet(255, 255, 255, 0);
IPAddress primaryDNS(8, 8, 8, 8);
IPAddress secondaryDNS(8, 8, 4, 4);

#define HTTP_PORT 80

int  status = WL_IDLE_STATUS;
bool wifiStarted = false;
bool setup_web_server_started = false;

static const char* kNtpServer1       = "pool.ntp.org";
static const char* kNtpServer2       = "time.nist.gov";
static const long  kGmtOffsetSec     = 0;
static const int   kDaylightOffsetSec = 0;

AsyncWebServer server(HTTP_PORT);

// ----------------------------------------------------------------------------
// WiFi event handlers
// ----------------------------------------------------------------------------

void WiFiStationConnected(WiFiEvent_t event, WiFiEventInfo_t info) {
    Serial.println(F("Connected to AP successfully!"));
}

void WiFiGotIP(WiFiEvent_t event, WiFiEventInfo_t info) {
    WifiConfig wCfg = wifiConfig_get();
    Serial.printf_P(PSTR("\nConnected to %s\n"), wCfg.ssid);
    Serial.print(F("IP: "));
    Serial.println(WiFi.localIP());
    configTime(kGmtOffsetSec, kDaylightOffsetSec, kNtpServer1, kNtpServer2);
    Serial.println(F("NTP sync requested"));
    wifiStarted = true;
}

void WiFiStationDisconnected(WiFiEvent_t event, WiFiEventInfo_t info) {
    Serial.println(F("Disconnected from WiFi"));
    Serial.print(F("Reason: "));
    Serial.println(info.wifi_sta_disconnected.reason);
    WiFi.reconnect();
    if (wifiStarted) {
        Timer_WIFIreconnect.previousMillis = millis();
        wifiStarted = false;
    }
}

static void registerWiFiEventsOnce() {
    if (wifiEventsRegistered) return;
    WiFi.onEvent(WiFiStationConnected,    WiFiEvent_t::ARDUINO_EVENT_WIFI_STA_CONNECTED);
    WiFi.onEvent(WiFiGotIP,              WiFiEvent_t::ARDUINO_EVENT_WIFI_STA_GOT_IP);
    WiFi.onEvent(WiFiStationDisconnected, WiFiEvent_t::ARDUINO_EVENT_WIFI_STA_DISCONNECTED);
    wifiEventsRegistered = true;
}

static void wifiStopAll() {
    WiFi.disconnect(true, true);
    WiFi.softAPdisconnect(true);
    delay(50);
}

// ----------------------------------------------------------------------------
// WiFi init — STA mode
// ----------------------------------------------------------------------------

void initWiFi_STA() {
    WifiConfig wCfg = wifiConfig_get();
    registerWiFiEventsOnce();
    wifiStopAll();
    WiFi.mode(WIFI_STA);
    WiFi.setAutoReconnect(true);
    WiFi.persistent(false);

#ifdef CUSTOM_NETWORK_CONFIG
    if (!WiFi.config(local_IP, gateway, subnet, primaryDNS, secondaryDNS)) {
        Serial.println(F("STA failed to configure static IP"));
    }
    {
        uint8_t bssid[6] = {0};
        sscanf(wCfg.bssid, "%hhx:%hhx:%hhx:%hhx:%hhx:%hhx",
               &bssid[0], &bssid[1], &bssid[2], &bssid[3], &bssid[4], &bssid[5]);
        WiFi.begin(wCfg.ssid, wCfg.password, 0, bssid, true);
    }
#else
    WiFi.begin(wCfg.ssid, wCfg.password);
#endif

    Serial.printf_P(PSTR("Trying STA connect [%s]\n"), wCfg.ssid);
}

// ----------------------------------------------------------------------------
// WiFi init — AP mode
// ----------------------------------------------------------------------------

void initWiFi_AP() {
    WifiConfig wCfg = wifiConfig_get();
    wifiStopAll();
    Serial.println(F("Setting AP (Access Point)"));
    WiFi.mode(WIFI_AP);

    uint8_t mac[6];
    WiFi.macAddress(mac);

    char apName[32];
    snprintf(apName, sizeof(apName), "CHERAN_%02X%02X%02X%02X%02X%02X",
             mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);

    const char* apPass  = wCfg.ap_password;
    const int   channel = 6;
    const bool  hidden  = false;
    const int   maxConn = 2;

    bool ok;
    if (apPass && strlen(apPass) >= 8) {
        ok = WiFi.softAP(apName, apPass, channel, hidden, maxConn);
    } else {
        ok = WiFi.softAP(apName, nullptr, channel, hidden, maxConn);
        Serial.println(F("AP password invalid (<8). Started OPEN AP."));
    }

    if (!ok) { Serial.println(F("Failed to start AP")); return; }

    Serial.print(F("AP name: ")); Serial.println(apName);
    Serial.print(F("AP IP:   ")); Serial.println(WiFi.softAPIP());
}

// ----------------------------------------------------------------------------
// WebSocket + WebServer
// ----------------------------------------------------------------------------

void setup_web_server_with_AP() {
    Serial.println(F("setting WiFi-AP"));
    initWiFi_AP();
    initWebSocket();
    initWebServer();
}

void setup_web_server_with_STA() {
    Serial.println(F("setting WiFi-STA"));
    initWiFi_STA();
    initWebSocket();
    initWebServer();
}

void cleanClients() {
    ws.cleanupClients();
}

void initWebSocket() {
    ws.onEvent(onEvent);
    server.addHandler(&ws);
}

String processor(const String& var) {
    return String(var == "STATE" ? "on" : "off");
}

void onRootRequest(AsyncWebServerRequest* request) {
    WifiConfig wCfg = wifiConfig_get();
    const char* pass = (strlen(wCfg.web_password) > 0) ? wCfg.web_password : http_password;
    if (!request->authenticate(http_username, pass))
        return request->requestAuthentication();

    String path = request->url();
    if (path == "/") path = "/index.html";
    request->send(LittleFS, path, "text/html");
}

void initWebServer() {
    server.on("/", onRootRequest);
    server.serveStatic("/", LittleFS, "/");
    server.on("/favicon.ico", HTTP_GET, [](AsyncWebServerRequest* request) {
        request->send(204);
    });
    server.begin();
}

// ----------------------------------------------------------------------------
// Session entry point — called from main.cpp setup()
// ----------------------------------------------------------------------------

void start_wifi_session() {
    WifiConfig wCfg = wifiConfig_get();
    if (wCfg.ap_mode) {
        setup_web_server_with_AP();
    } else {
        setup_web_server_with_STA();
    }
}
