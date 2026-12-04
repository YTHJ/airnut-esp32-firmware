#pragma once

#include <stdbool.h>

void sensorsInit();
void sensorsStart();

// SenseAir S8 single-point zero calibration. The exact Modbus register depends
// on the S8 firmware revision - see docs/HARDWARE.md. Returns false when the
// sensor did not acknowledge.
bool sensorsCo2Zero();
