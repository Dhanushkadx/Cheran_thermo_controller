#include "pid_controller.h"
#include "thermo_config.h"
#include "socket_function.h"
#include "pinsx.h"
#include <Arduino.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <PID_v1.h>
#ifdef LIBRARY_VERSION
#undef LIBRARY_VERSION
#endif
#include <PID_AutoTune_v0.h>
#include <max6675.h>

static const int SSR_PIN = OUTPUT_PIN_1;
static const unsigned long CYCLE_TIME_MS  = 2000UL;
static const double PREDICTION_HORIZON_SEC = 18.0;
static const double RATE_FILTER_ALPHA = 0.25;
static const double MAX_PREDICTION_RISE_C = 40.0;

static MAX6675 thermocouple(MAX_SCK, MAX_CS, MAX_SO);
static double setpoint    = 200.0;
static double inputTemp   = 0.0;
static double pidInput    = 0.0;
static double outputPower = 0.0;

static PID myPID(&pidInput, &outputPower, &setpoint, 2.0, 0.5, 1.0, DIRECT);
static PID_ATune autoTune(&inputTemp, &outputPower);
static unsigned long cycleStart = 0;
static bool ssrOn = false;
static bool autoTuneRunning = false;
static bool hasValidTempSample = false;
static bool sensorFaultState = true;
static ThermoConfig lastCfg = { 200.0, 2.0, 0.5, 1.0, true, 0.0, 0.0, 0.0, 1.5, 40.0, 30, 0, 2000, 0.0 };

static bool g_pidEnabled     = true;
static bool g_manualSsrOn    = false;
static bool g_prevPidEnabled = true;

void pidSetEnabled(bool en)  { g_pidEnabled  = en; }
bool pidIsEnabled()           { return g_pidEnabled; }
void pidSetManualSsr(bool on) { g_manualSsrOn = on; }
bool pidGetManualSsr()        { return g_manualSsrOn; }
bool pidGetSsrActive()        { return ssrOn; }

static double estimatePidInput(double currentTemp, unsigned long sampleMs) {
    static bool hasPrevSample = false;
    static double prevTemp = 0.0;
    static unsigned long prevSampleMs = 0;
    static double filteredRiseRateCps = 0.0;

    if (!hasPrevSample) {
        hasPrevSample = true;
        prevTemp = currentTemp;
        prevSampleMs = sampleMs;
        filteredRiseRateCps = 0.0;
        return currentTemp;
    }

    double dtSec = (double)(sampleMs - prevSampleMs) / 1000.0;
    if (dtSec > 0.0) {
        double instantRiseRateCps = (currentTemp - prevTemp) / dtSec;
        filteredRiseRateCps += RATE_FILTER_ALPHA * (instantRiseRateCps - filteredRiseRateCps);
    }

    prevTemp = currentTemp;
    prevSampleMs = sampleMs;

    double risingRateCps = filteredRiseRateCps;
    if (risingRateCps < 0.0) risingRateCps = 0.0;

    double predictedRiseC = risingRateCps * PREDICTION_HORIZON_SEC;
    if (predictedRiseC > MAX_PREDICTION_RISE_C) predictedRiseC = MAX_PREDICTION_RISE_C;

    return currentTemp + predictedRiseC;
}

static void finishAutoTune(bool applyTunings) {
    autoTune.Cancel();
    autoTuneRunning = false;

    if (!applyTunings) {
        outputPower = 0;
        Serial.println("[ATUNE] canceled");
        return;
    }

    double kp = autoTune.GetKp();
    double ki = autoTune.GetKi();
    double kd = autoTune.GetKd();
    myPID.SetTunings(kp, ki, kd);
    Serial.printf("[ATUNE] complete Kp=%.3f Ki=%.3f Kd=%.3f\n", kp, ki, kd);

    ThermoConfig tunedCfg = lastCfg;
    tunedCfg.Kp = kp;
    tunedCfg.Ki = ki;
    tunedCfg.Kd = kd;
    thermoConfig_set_nb(tunedCfg);
    thermoConfig_persist();
    lastCfg = tunedCfg;
    Serial.println("[ATUNE] gains saved to FS");
}

bool pidAutoTuneStart() {
    if (autoTuneRunning) return false;
    if (!g_pidEnabled) return false;

    ThermoConfig cfg;
    if (!thermoConfig_get(cfg)) return false;
    if (!cfg.autoMode) return false;
    if (!hasValidTempSample || sensorFaultState) return false;

    outputPower = 128.0;
    autoTune.SetNoiseBand(cfg.atNoiseBand);
    autoTune.SetOutputStep(cfg.atOutputStep);
    autoTune.SetLookbackSec(cfg.atLookbackSec);
    autoTune.SetControlType(1);
    autoTuneRunning = true;
    Serial.printf("[ATUNE] started at SP=%.2f temp=%.2f\n", cfg.setpoint, inputTemp);
    return true;
}

void pidAutoTuneCancel() {
    if (!autoTuneRunning) return;
    finishAutoTune(false);
}

bool pidAutoTuneIsRunning() {
    return autoTuneRunning;
}

void setupPidController() {
    pinMode(SSR_PIN, OUTPUT);
    digitalWrite(SSR_PIN, LOW); // SSR OFF

    ThermoConfig cfg;
    thermoConfig_get(cfg);   // mutex is free at setup time; always succeeds
    setpoint = cfg.setpoint;
    pidInput = inputTemp;
    myPID.SetTunings(cfg.Kp, cfg.Ki, cfg.Kd);
    myPID.SetMode(cfg.autoMode ? AUTOMATIC : MANUAL);
    myPID.SetOutputLimits(0, 255);
    myPID.SetSampleTime(250);

    cycleStart = millis();
}

static void pushStateNow() {
    ThermoState state = { inputTemp, outputPower, lastCfg.autoMode,
                          sensorFaultState, autoTuneRunning,
                          g_pidEnabled, g_manualSsrOn, ssrOn };
    wsPushThermoState(state);
}

static void updateSsrOutput() {
    static unsigned long lockedOnTime = 0;

    unsigned long now     = millis();
    unsigned long elapsed = now - cycleStart;

    // Hard-cut heater output immediately above setpoint in normal PID mode.
    if (!autoTuneRunning && inputTemp >= setpoint) {
        lockedOnTime = 0;
        if (ssrOn) {
            ssrOn = false;
            digitalWrite(SSR_PIN, LOW);
            Serial.println("[SSR] OFF hard-cut above setpoint");
            pushStateNow();
        } else {
            digitalWrite(SSR_PIN, LOW);
        }
        return;
    }

    if (elapsed >= CYCLE_TIME_MS) {
        // Lock on-time once per cycle from the current output.
        cycleStart = now;
        elapsed    = 0;
        unsigned long onTime = map((int)outputPower, 0, 255, 0, CYCLE_TIME_MS);
        unsigned long minOnTime = lastCfg.ssrMinOnMs < 0 ? 0UL : (unsigned long)lastCfg.ssrMinOnMs;
        unsigned long maxOnTime = lastCfg.ssrMaxOnMs <= 0 ? CYCLE_TIME_MS : (unsigned long)lastCfg.ssrMaxOnMs;
        if (maxOnTime > CYCLE_TIME_MS) maxOnTime = CYCLE_TIME_MS;
        if (minOnTime > maxOnTime) minOnTime = maxOnTime;
        if (outputPower < lastCfg.ssrOnThreshold) onTime = 0;
        if (onTime > maxOnTime) onTime = maxOnTime;
        if (onTime > 0 && onTime < minOnTime) onTime = minOnTime;
        lockedOnTime = onTime;
        Serial.printf("[SSR] cycle: output=%.1f lockedOn=%lums min=%d max=%d th=%.1f\n",
                      outputPower, lockedOnTime, lastCfg.ssrMinOnMs, lastCfg.ssrMaxOnMs, lastCfg.ssrOnThreshold);
    }

    if (elapsed < lockedOnTime) {
        if (!ssrOn) {
            ssrOn = true;
            digitalWrite(SSR_PIN, HIGH);
            Serial.println("[SSR] ON");
            pushStateNow();
        }
    } else {
        if (ssrOn) {
            ssrOn = false;
            digitalWrite(SSR_PIN, LOW);
            Serial.println("[SSR] OFF");
            pushStateNow();
        }
    }
}

void pidControllerStep() {
    ThermoConfig cfg;
    if (thermoConfig_get(cfg)) {
        if (!autoTuneRunning && cfg.autoMode && fabs(cfg.setpoint - lastCfg.setpoint) > 0.5) {
            // Setpoint changed; wipe the integrator so old windup does not carry over.
            outputPower = 0;
            myPID.SetMode(MANUAL);
            myPID.SetMode(AUTOMATIC);
            Serial.printf("[PID] setpoint changed %.1f->%.1f, integrator reset\n",
                          lastCfg.setpoint, cfg.setpoint);
        }
        setpoint = cfg.setpoint;
        if (!autoTuneRunning && (cfg.Kp != lastCfg.Kp || cfg.Ki != lastCfg.Ki || cfg.Kd != lastCfg.Kd)) {
            myPID.SetTunings(cfg.Kp, cfg.Ki, cfg.Kd);
        }
        if (cfg.autoMode != lastCfg.autoMode && !autoTuneRunning) {
            myPID.SetMode(cfg.autoMode ? AUTOMATIC : MANUAL);
        }
        if (!cfg.autoMode && !autoTuneRunning) {
            outputPower = cfg.manualOutput;
        }
        lastCfg = cfg;
    }

    // PID enabled → disabled: cancel autotune, zero output, SSR off
    if (!g_pidEnabled && g_prevPidEnabled) {
        if (autoTuneRunning) finishAutoTune(false);
        outputPower = 0;
        ssrOn = false;
        digitalWrite(SSR_PIN, LOW);
        Serial.println("[PID] disabled — SSR forced OFF");
        pushStateNow();
    }
    // PID disabled → enabled: reset integrator so stale windup doesn't spike output
    if (g_pidEnabled && !g_prevPidEnabled) {
        outputPower = 0;
        myPID.SetMode(MANUAL);
        myPID.SetMode(AUTOMATIC);
        Serial.println("[PID] re-enabled — integrator reset");
    }
    g_prevPidEnabled = g_pidEnabled;

    static unsigned long lastRead = 0;
    unsigned long now = millis();

    if (now - lastRead >= 250) {
        double raw = thermocouple.readCelsius();
        sensorFaultState = isnan(raw);
        if (!sensorFaultState) {
            inputTemp = raw + lastCfg.tempOffset;
            double est = estimatePidInput(inputTemp, now);
            // Above setpoint we are cooling; prediction only amplifies noise there.
            pidInput = (inputTemp > setpoint) ? inputTemp : est;
            hasValidTempSample = true;
        }
        lastRead = now;
        Serial.printf("temp:%.2f  pid:%.2f  setpoint:%.2f  out:%.1f  mode:%s\n",
                      inputTemp, pidInput, setpoint, outputPower,
                      !g_pidEnabled ? "DISABLED" :
                      (autoTuneRunning ? "ATUNE" : (lastCfg.autoMode ? "AUTO" : "MANUAL")));
    }

    // Push state to WS tx queue every 2 s (50 ms step x 40 = 2000 ms)
    static uint8_t broadcastTick = 0;

    if (!g_pidEnabled) {
        outputPower = 0;
        if (sensorFaultState) g_manualSsrOn = false;  // safety: clear on sensor fault
        bool targetSsr = g_manualSsrOn;
        if (ssrOn != targetSsr) {
            ssrOn = targetSsr;
            digitalWrite(SSR_PIN, ssrOn ? HIGH : LOW);
            Serial.printf("[SSR] manual %s\n", ssrOn ? "ON" : "OFF");
            pushStateNow();
        }
        if (++broadcastTick >= 40) {
            broadcastTick = 0;
            ThermoState state = { inputTemp, outputPower, lastCfg.autoMode,
                                  sensorFaultState, autoTuneRunning,
                                  false, g_manualSsrOn, ssrOn };
            wsPushThermoState(state);
        }
        return;
    }

    if (sensorFaultState) {
        if (autoTuneRunning) finishAutoTune(false);
        outputPower = 0;
        pidInput = inputTemp;
        if (ssrOn) { ssrOn = false; digitalWrite(SSR_PIN, LOW); pushStateNow(); }
        else        { digitalWrite(SSR_PIN, LOW); }
    } else if (autoTuneRunning) {
        if (autoTune.Runtime() != 0) {
            finishAutoTune(true);
        }
        updateSsrOutput();
    } else {
        bool nowAboveSp = (inputTemp >= setpoint);

        // Clear the integrator before compute so stored heat demand cannot keep output positive.
        if (nowAboveSp) {
            outputPower = 0;
            myPID.SetMode(MANUAL);
            myPID.SetMode(AUTOMATIC);
            Serial.println("[PID] above setpoint, integrator reset");
        } else {
            myPID.Compute();
        }

        updateSsrOutput();
    }

    if (++broadcastTick >= 40) {
        broadcastTick = 0;
        ThermoState state = { inputTemp, outputPower, lastCfg.autoMode,
                              sensorFaultState, autoTuneRunning,
                              true, false, ssrOn };
        wsPushThermoState(state);
    }
}
