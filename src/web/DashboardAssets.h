#pragma once

#include <Arduino.h>

// The status page's sensor dashboard (DashboardAssets.cpp), in flash
extern const char htmlDashboard[];   // printf template: version, I2C SDA pin, SCL pin, version
extern const char htmlDeviceSensors[];   // printf template: detected sensors (HTML), SDA pin, SCL pin
extern const char cssDashboard[];    // Served as /dashboard.css
extern const char jsDashboard[];     // Served as /dashboard.js
