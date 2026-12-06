// XType: distraction-free writing firmware for FreeInk-supported e-paper devices.
#include <Arduino.h>

#include "App.h"

// The default 8 KB loop-task stack is what a bare HTTPS sketch needs; the sync
// path reaches the TLS handshake several calls deeper than that.
SET_LOOP_TASK_STACK_SIZE(12 * 1024);

static App app;

void setup() { app.begin(); }

void loop() { app.run(); }
