#pragma once

#include <Arduino.h>

// Power monitor shunt resistors, the same for every chip of a model (and every INA3221 channel).
// Persisted settings (CSensorsModule registers them, the Device web page edits them), read on every
// poll so a change applies from the next reading.
#define INA219_DEFAULT_SHUNT_MOHM 100   // The common breakout boards use an R100 (0.1 ohm) shunt
#define INA3221_DEFAULT_SHUNT_MOHM 100
#define INA_MAX_SHUNT_MOHM 10000

struct sensor_settings_t {
  uint16_t ina219ShuntMilliOhm;    // 1..INA_MAX_SHUNT_MOHM
  uint16_t ina3221ShuntMilliOhm;   // All channels
};

extern sensor_settings_t sensorSettings;
