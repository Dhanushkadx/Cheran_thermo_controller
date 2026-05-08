#include "mqtt_brokerx.h"
#include "thermo_config.h"
#include "pid_controller.h"

#include <esp_heap_caps.h>
#include <time.h>

#ifdef MQTT_SECURE
#include "mqtt_secure_config.h"
WiFiClientSecure espClient;
#else
WiFiClient espClient;
#endif

// ----------------------------------------------------------------------------
// Internals
// ----------------------------------------------------------------------------
namespace {

static PubSubClient mqttClient(espClient);

static char g_deviceId[32] = {};
static char g_topicTelemetry[64] = {};
static char g_topicCmd[64] = {};

static _callbackFunctionType7 fn_onConnect    = nullptr;
static _callbackFunctionType7 fn_onDisconnect = nullptr;

static uint32_t g_lastTelemetryMs = 0;
static constexpr uint32_t kTelemetryIntervalMs = 30000;

static uint64_t current_ts_ms() {
    struct timeval tv{};
    if (gettimeofday(&tv, nullptr) == 0 && tv.tv_sec > 1700000000)
        return (uint64_t)tv.tv_sec * 1000ULL + (uint64_t)(tv.tv_usec / 1000ULL);
    return (uint64_t)millis();
}

static bool tls_time_ready() {
    time_t now = time(nullptr);
    return now > 1700000000;
}

// Inbound command: update thermo config from JSON keys
static void handleCmd(const uint8_t* payload, unsigned int len) {
    StaticJsonDocument<256> doc;
    if (deserializeJson(doc, payload, len)) return;

    ThermoConfig cfg;
    if (!thermoConfig_get(cfg)) return;

    bool changed = false;
    if (doc.containsKey("setpoint")) { cfg.setpoint     = doc["setpoint"].as<double>(); changed = true; }
    if (doc.containsKey("kp"))       { cfg.Kp           = doc["kp"].as<double>();       changed = true; }
    if (doc.containsKey("ki"))       { cfg.Ki           = doc["ki"].as<double>();       changed = true; }
    if (doc.containsKey("kd"))       { cfg.Kd           = doc["kd"].as<double>();       changed = true; }
    if (doc.containsKey("output"))   { cfg.manualOutput = doc["output"].as<double>();   changed = true; }
    if (doc.containsKey("atNb"))     { cfg.atNoiseBand  = doc["atNb"].as<double>();     changed = true; }
    if (doc.containsKey("atStep"))   { cfg.atOutputStep = doc["atStep"].as<double>();   changed = true; }
    if (doc.containsKey("atLb"))     { cfg.atLookbackSec= doc["atLb"].as<int>();        changed = true; }
    if (doc.containsKey("ssrMin"))   { cfg.ssrMinOnMs   = doc["ssrMin"].as<int>();      changed = true; }
    if (doc.containsKey("ssrMax"))   { cfg.ssrMaxOnMs   = doc["ssrMax"].as<int>();      changed = true; }
    if (doc.containsKey("ssrTh"))    { cfg.ssrOnThreshold = doc["ssrTh"].as<double>();  changed = true; }
    if (doc.containsKey("autotune")) {
        const char* cmd = doc["autotune"] | "";
        if (strcmp(cmd, "START") == 0) {
            pidAutoTuneStart();
            return;
        }
        if (strcmp(cmd, "CANCEL") == 0) {
            pidAutoTuneCancel();
            return;
        }
    }
    if (doc.containsKey("mode")) {
        cfg.autoMode = (strcmp(doc["mode"] | "AUTO", "AUTO") == 0);
        changed = true;
    }
    if (changed) thermoConfig_set(cfg);
}

} // namespace

// ----------------------------------------------------------------------------
// PubSubClient callback
// ----------------------------------------------------------------------------
void callback(char* topic, byte* payload, unsigned int length) {
    if (strcmp(topic, g_topicCmd) == 0) {
        handleCmd(payload, length);
    }
}

// ----------------------------------------------------------------------------
// Public API
// ----------------------------------------------------------------------------
bool mqtt_is_connected() { return mqttClient.connected(); }
const char* mqtt_device_id() { return g_deviceId; }

void mqtt_rx_init() {}   // queue not needed — callback is synchronous
void mqtt_tx_init() {}

void callback_onMQTT_connection(_callbackFunctionType7 pFn)    { fn_onConnect    = pFn; }
void callback_onMQTT_disconnection(_callbackFunctionType7 pFn) { fn_onDisconnect = pFn; }

void mqtt_load_cfg_index()              {}
void mqtt_invalidate_zone_cfg_versions() {}

// Stubs for BlackWire event functions — not used in thermostat
void mqtt_publish_latest_attributes()                                                  {}
void mqtt_publish_status(const char*, const char*, bool)                              {}
void mqtt_publish_zone_event(uint8_t, bool)                                           {}
void mqtt_publish_alarm_event(const char*, int, const char*, const char*)             {}
void mqtt_publish_power_event(bool)                                                    {}
void mqtt_publish_sms_received_event(const char*, const char*)                        {}
void mqtt_publish_boot_snapshot()                                                      {}
void publish_incomming_sms_to_mqtt(char*, char*)                                      {}

void setup_subscriptions() {
    mqttClient.subscribe(g_topicCmd);
    Serial.printf("[mqtt] subscribed: %s\n", g_topicCmd);
}

void mqtt_publish_telemetry() {
    if (!mqttClient.connected()) return;

    ThermoConfig cfg;
    if (!thermoConfig_get(cfg)) return;

    StaticJsonDocument<256> doc;
    doc["ts"]       = current_ts_ms();
    doc["setpoint"] = cfg.setpoint;
    doc["kp"]       = cfg.Kp;
    doc["ki"]       = cfg.Ki;
    doc["kd"]       = cfg.Kd;
    doc["mode"]     = cfg.autoMode ? "AUTO" : "MANUAL";
    doc["autotune"] = pidAutoTuneIsRunning() ? "RUNNING" : "IDLE";
    doc["atNb"]     = cfg.atNoiseBand;
    doc["atStep"]   = cfg.atOutputStep;
    doc["atLb"]     = cfg.atLookbackSec;
    doc["ssrMin"]   = cfg.ssrMinOnMs;
    doc["ssrMax"]   = cfg.ssrMaxOnMs;
    doc["ssrTh"]    = cfg.ssrOnThreshold;
    doc["heap"]     = ESP.getFreeHeap();

    char buf[256];
    size_t n = serializeJson(doc, buf, sizeof(buf));
    if (n > 0) mqttClient.publish(g_topicTelemetry, buf, false);
}

void reconnectMQTT() {
    if (WiFi.status() != WL_CONNECTED) return;

#ifdef MQTT_SECURE
    if (!tls_time_ready()) {
        configTime(0, 0, "pool.ntp.org", "time.nist.gov");
        Serial.println(F("[mqtt] waiting for NTP sync..."));
        return;
    }
#endif

    Serial.printf("[mqtt] connecting as %s ...\n", g_deviceId);

#ifdef MQTT_SECURE
    bool ok = mqttClient.connect(g_deviceId, MQTT_SECURE_USERNAME, MQTT_SECURE_PASSWORD);
#else
    bool ok = mqttClient.connect(g_deviceId);
#endif

    if (ok) {
        Serial.println(F("[mqtt] connected"));
        setup_subscriptions();
        if (fn_onConnect) fn_onConnect();
    } else {
        Serial.printf("[mqtt] failed rc=%d, retry in 5s\n", mqttClient.state());
    }
}

void setup_mqtt() {
    uint8_t mac[6];
    WiFi.macAddress(mac);
    snprintf(g_deviceId, sizeof(g_deviceId), "cheran_%02X%02X%02X",
             mac[3], mac[4], mac[5]);

    snprintf(g_topicTelemetry, sizeof(g_topicTelemetry), "cheran/%s/telemetry", g_deviceId);
    snprintf(g_topicCmd,       sizeof(g_topicCmd),       "cheran/%s/cmd",       g_deviceId);

#ifdef MQTT_SECURE
    espClient.setCACert(ca_cert);
    mqttClient.setServer(MQTT_SECURE_SERVER, MQTT_SECURE_PORT);
#endif

    mqttClient.setCallback(callback);
    mqttClient.setKeepAlive(60);
    mqttClient.setBufferSize(512);

    Serial.printf("[mqtt] device id: %s\n", g_deviceId);
}

void mqtt_init() {
    mqtt_rx_init();
    mqtt_tx_init();
    setup_mqtt();
}

void mqtt_com_loop() {
    if (!mqttClient.connected()) {
        static uint32_t lastRetryMs = 0;
        if (millis() - lastRetryMs > 5000) {
            lastRetryMs = millis();
            reconnectMQTT();
            if (!mqttClient.connected() && fn_onDisconnect) fn_onDisconnect();
        }
        return;
    }

    mqttClient.loop();

    if (millis() - g_lastTelemetryMs > kTelemetryIntervalMs) {
        g_lastTelemetryMs = millis();
        mqtt_publish_telemetry();
    }
}
