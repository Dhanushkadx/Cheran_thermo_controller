#include <Arduino.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include "thermo_config.h"
#include "wifi_config.h"
#include "universalEvent.h"
#include "pid_controller.h"
#include "mqtt_brokerx.h"
#include "async_web_server.h"
#include "socket_function.h"

void pidTask(void* pvParameters) {
    (void)pvParameters;

    for (;;) {
        pidControllerStep();
        vTaskDelay(pdMS_TO_TICKS(50));
    }
}

void mqttTask(void* pvParameters) {
    (void)pvParameters;

    for (;;) {
        mqtt_com_loop();
        vTaskDelay(pdMS_TO_TICKS(100));
    }
}

void initGPIO() {
    // Initialize GPIO pins as needed
    pinMode(LED_BUILTIN, OUTPUT);
    
}

void setup() {
    Serial.begin(115200);
    delay(100);
    initGPIO();

    thermoConfig_init();     // mount LittleFS, load saved thermo config
    wifiConfig_init();       // load saved WiFi config (LittleFS already mounted)
    universalEvent_init();   // start UART command task on Core 0

    setupPidController();
   
    start_wifi_session();
    wsTxTaskBegin();         // create state queue + start WS tx task on Core 0
    mqtt_init();


// Initiaze tasks for web server, MQTT, and other components as needed
 xTaskCreatePinnedToCore(pidTask, "PID", 4096, nullptr, 1, nullptr, 1);
 xTaskCreatePinnedToCore(mqttTask, "MQTT", 4096, nullptr, 1, nullptr, 1);

}

void loop() {
    delay(1000);
}
