#pragma once

// Starts the UART command parsing task (pinned to Core 0).
// Call after thermoConfig_init().
//
// Supported commands (send over Serial, terminated with \n):
//   SP=<float>        set setpoint (°C)
//   KP=<float>        set proportional gain
//   KI=<float>        set integral gain
//   KD=<float>        set derivative gain
//   MODE=AUTO|MANUAL  set PID mode
//   AUTOTUNE=START    run relay autotune around the current setpoint
//   AUTOTUNE=CANCEL   stop autotune
//   STATUS            print current config
void universalEvent_init();
