#pragma once

// LoriiniSensor's compile-time options for Loriini Base (read by the library too). The defaults are in
// the library's src/loriini/Configuration.h.

// Name on screen and the web pages (until it's changed on the Device page), the setup access point's
// name with the chip id appended, and the Home Assistant node id: keep it, or Home Assistant sees new
// devices
#define LORIINI_DEVICE_NAME "LoriiniSensor"

// Web pages' title and header
#define LORIINI_PRODUCT_NAME "Loriini Sensor"
#define LORIINI_PROJECT_URL "https://github.com/jaisor/LoriiniSensor"

// Where the settings are stored (NVS namespace, at most 15 characters)
#define LORIINI_SETTINGS_NAMESPACE "lsensor"

// Default MQTT base topic; the device id is appended
#define LORIINI_MQTT_TOPIC "loriini_sensor"

// The sensor pages are the carousel; the time is in the status bar
#define LORIINI_NO_CLOCK_PAGE
