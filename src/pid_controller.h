#pragma once

#include <Arduino.h>

void setupPidController();
void pidControllerStep();
bool pidAutoTuneStart();
void pidAutoTuneCancel();
bool pidAutoTuneIsRunning();

void pidSetEnabled(bool en);
bool pidIsEnabled();
void pidSetManualSsr(bool on);
bool pidGetManualSsr();
bool pidGetSsrActive();
