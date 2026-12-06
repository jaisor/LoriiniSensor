#pragma once

#include <Arduino.h>

// printf templates - a literal percent sign is written %%
// In flash (PROGMEM): print them with printf_P, which is printf on the ESP32
extern const char htmlTop[] PROGMEM;
extern const char htmlBottom[] PROGMEM;
extern const char htmlMain[] PROGMEM;
extern const char htmlWifi[] PROGMEM;
extern const char htmlDeviceTop[] PROGMEM;
extern const char htmlDeviceScreen[] PROGMEM;
extern const char htmlDeviceSound[] PROGMEM;
extern const char htmlDeviceSleep[] PROGMEM;
extern const char htmlDeviceBottom[] PROGMEM;
extern const char htmlMqtt[] PROGMEM;

extern const char cssPico[] PROGMEM;       // CSSAssets.cpp, served as is
extern const char cssDashboard[] PROGMEM;  // DashboardAssets.cpp, the status page's sensor dashboard
extern const char jsDashboard[] PROGMEM;
