#include "socket_function.h"
#include "thermo_config.h"
#include "pid_controller.h"

AsyncWebSocket ws("/ws");

// ----------------------------------------------------------------------------
// Single-slot overwrite queue: PID task (Core 1) pushes, tx task drains
// ----------------------------------------------------------------------------
static QueueHandle_t g_stateQ = nullptr;

// Sends all config fields to one client (on connect) or all clients (after autotune).
static void sendConfigSnapshot(AsyncWebSocketClient* client = nullptr) {
    ThermoConfig cfg;
    if (!thermoConfig_get(cfg)) return;

    StaticJsonDocument<384> doc;
    doc["setpoint"]   = cfg.setpoint;
    doc["kp"]         = cfg.Kp;
    doc["ki"]         = cfg.Ki;
    doc["kd"]         = cfg.Kd;
    doc["offset"]     = cfg.tempOffset;
    doc["ovComp"]     = cfg.overshootComp;
    doc["atNb"]       = cfg.atNoiseBand;
    doc["atStep"]     = cfg.atOutputStep;
    doc["atLb"]       = cfg.atLookbackSec;
    doc["ssrMin"]     = cfg.ssrMinOnMs;
    doc["ssrMax"]     = cfg.ssrMaxOnMs;
    doc["ssrTh"]      = cfg.ssrOnThreshold;
    doc["manOut"]     = cfg.manualOutput;
    doc["mode"]       = cfg.autoMode ? "AUTO" : "MANUAL";
    doc["pidEnabled"] = pidIsEnabled();
    doc["manualSsrOn"]= pidGetManualSsr();
    doc["ssrActive"]  = pidGetSsrActive();

    char buf[384];
    size_t n = serializeJson(doc, buf, sizeof(buf));
    if (n == 0) return;
    if (client) client->text(buf, n);
    else        ws.textAll(buf, n);
}

static void wsTxTask(void*) {
    ThermoState s{};
    bool prevAutoTuneRunning = false;
    for (;;) {
        if (xQueueReceive(g_stateQ, &s, portMAX_DELAY) != pdTRUE) continue;
        if (ws.count() == 0) { prevAutoTuneRunning = s.autoTuneRunning; continue; }

        // Real-time telemetry only — config is sent once on connect
        StaticJsonDocument<256> doc;
        if (s.sensorFault) doc["temp"] = nullptr;
        else               doc["temp"] = round(s.temp * 10.0) / 10.0;
        doc["output"]      = s.output;
        doc["mode"]        = s.autoMode ? "AUTO" : "MANUAL";
        doc["sensorFault"] = s.sensorFault;
        doc["autotune"]    = s.autoTuneRunning ? "RUNNING" : "IDLE";
        doc["pidEnabled"]  = s.pidEnabled;
        doc["manualSsrOn"] = s.manualSsrOn;
        doc["ssrActive"]   = s.ssrActive;

        char buf[256];
        size_t n = serializeJson(doc, buf, sizeof(buf));
        if (n > 0) ws.textAll(buf, n);

        // Autotune just finished — push updated gains to all connected clients
        if (prevAutoTuneRunning && !s.autoTuneRunning) {
            sendConfigSnapshot();
        }
        prevAutoTuneRunning = s.autoTuneRunning;
    }
}

void wsTxTaskBegin() {
    g_stateQ = xQueueCreate(1, sizeof(ThermoState));
    xTaskCreatePinnedToCore(wsTxTask, "wsTx", 3072, nullptr, 2, nullptr, 0);
}

void wsPushThermoState(const ThermoState& state) {
    if (g_stateQ) xQueueOverwrite(g_stateQ, &state);
}

// ----------------------------------------------------------------------------
// Inbound frame reassembly
// ----------------------------------------------------------------------------
static char*    ws_buf       = nullptr;
static uint32_t ws_client_id = 0;
static size_t   ws_expected  = 0;
static const size_t WS_MAX   = 256;

static void wsFreeBuffer() {
    free(ws_buf);
    ws_buf       = nullptr;
    ws_expected  = 0;
    ws_client_id = 0;
}

static void wsSendErr(AsyncWebSocketClient* c, const char* msg) {
    StaticJsonDocument<96> r;
    r["err"] = msg;
    char buf[96];
    serializeJson(r, buf, sizeof(buf));
    c->text(buf);
}

static void wsSendOk(AsyncWebSocketClient* c) {
    c->text("{\"ok\":true}");
}

// ----------------------------------------------------------------------------
// Inbound command dispatcher — keys match index.html sends
// ----------------------------------------------------------------------------
static void processMessage(AsyncWebSocketClient* client,
                           const char* buf, size_t len) {
    StaticJsonDocument<256> req;
    if (deserializeJson(req, buf, len)) {
        wsSendErr(client, "bad json");
        return;
    }

    ThermoConfig cfg;
    if (!thermoConfig_get(cfg)) {
        wsSendErr(client, "config busy");
        return;
    }

    bool changed = false;

    if (req.containsKey("setpoint")) { cfg.setpoint       = req["setpoint"].as<double>(); changed = true; }
    if (req.containsKey("kp"))       { cfg.Kp             = req["kp"].as<double>();       changed = true; }
    if (req.containsKey("ki"))       { cfg.Ki             = req["ki"].as<double>();       changed = true; }
    if (req.containsKey("kd"))       { cfg.Kd             = req["kd"].as<double>();       changed = true; }
    if (req.containsKey("output"))   { cfg.manualOutput   = req["output"].as<double>();   changed = true; }
    if (req.containsKey("offset"))   { cfg.tempOffset     = req["offset"].as<double>();   changed = true; }
    if (req.containsKey("ovComp"))   { cfg.overshootComp  = req["ovComp"].as<double>();   changed = true; }
    if (req.containsKey("atNb"))     { cfg.atNoiseBand    = req["atNb"].as<double>();     changed = true; }
    if (req.containsKey("atStep"))   { cfg.atOutputStep   = req["atStep"].as<double>();   changed = true; }
    if (req.containsKey("atLb"))     { cfg.atLookbackSec  = req["atLb"].as<int>();        changed = true; }
    if (req.containsKey("ssrMin"))   { cfg.ssrMinOnMs     = req["ssrMin"].as<int>();      changed = true; }
    if (req.containsKey("ssrMax"))   { cfg.ssrMaxOnMs     = req["ssrMax"].as<int>();      changed = true; }
    if (req.containsKey("ssrTh"))    { cfg.ssrOnThreshold = req["ssrTh"].as<double>();    changed = true; }
    if (req.containsKey("mode")) {
        cfg.autoMode = (strcmp(req["mode"] | "AUTO", "AUTO") == 0);
        Serial.printf("[WS] mode -> %s\n", cfg.autoMode ? "AUTO" : "MANUAL");
        changed = true;
    }
    if (req.containsKey("pidEnabled")) {
        pidSetEnabled(req["pidEnabled"].as<bool>());
        wsSendOk(client);
        return;
    }
    if (req.containsKey("manualSsr")) {
        pidSetManualSsr(req["manualSsr"].as<bool>());
        wsSendOk(client);
        return;
    }
    if (req.containsKey("autotune")) {
        const char* cmd = req["autotune"] | "";
        if (strcmp(cmd, "START") == 0) {
            pidAutoTuneStart() ? wsSendOk(client) : wsSendErr(client, "autotune start failed");
            return;
        }
        if (strcmp(cmd, "CANCEL") == 0) {
            pidAutoTuneCancel();
            wsSendOk(client);
            return;
        }
        wsSendErr(client, "bad autotune cmd");
        return;
    }

    if (!changed) { wsSendErr(client, "no known keys"); return; }

    thermoConfig_set(cfg) ? wsSendOk(client) : wsSendErr(client, "save failed");
}

void handleWebSocketMessage(AsyncWebSocketClient* client, void* arg,
                            uint8_t* data, size_t len) {
    AwsFrameInfo* info = (AwsFrameInfo*)arg;
    if (info->opcode != WS_TEXT) return;

    if (info->index == 0) {
        wsFreeBuffer();
        ws_client_id = client->id();
        ws_expected  = info->len;
        if (ws_expected == 0 || ws_expected > WS_MAX) {
            wsSendErr(client, "msg too large");
            return;
        }
        ws_buf = (char*)malloc(ws_expected + 1);
        if (!ws_buf) { wsSendErr(client, "no memory"); return; }
    }

    if (ws_client_id != client->id() || !ws_buf) return;
    if ((info->index + len) > ws_expected) { wsFreeBuffer(); return; }

    memcpy(ws_buf + info->index, data, len);

    if (info->index + len == ws_expected) {
        ws_buf[ws_expected] = '\0';
        processMessage(client, ws_buf, ws_expected);
        wsFreeBuffer();
    }
}

// ----------------------------------------------------------------------------
// WebSocket event dispatcher
// ----------------------------------------------------------------------------
void onEvent(AsyncWebSocket* server, AsyncWebSocketClient* client,
             AwsEventType type, void* arg, uint8_t* data, size_t len) {
    switch (type) {
        case WS_EVT_CONNECT:
            Serial.printf("[ws] client #%u connected from %s\n",
                          client->id(), client->remoteIP().toString().c_str());
            sendConfigSnapshot(client);
            break;
        case WS_EVT_DISCONNECT:
            wsFreeBuffer();
            Serial.printf("[ws] client #%u disconnected\n", client->id());
            break;
        case WS_EVT_DATA:
            handleWebSocketMessage(client, arg, data, len);
            break;
        case WS_EVT_PONG:
        case WS_EVT_ERROR:
            break;
    }
}
