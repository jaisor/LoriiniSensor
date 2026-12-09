// LoriiniSensor: shows and publishes the readings of the I2C sensors it finds. Loriini Base runs the
// board, WiFi, the web UI, settings, MQTT and the screen; this registers the sensors module and its
// pages, then starts it.

#include <Arduino.h>
#include <Loriini.h>

#include "LegacySettings.h"
#include "SensorsModule.h"
#ifdef LORIINI_SCREEN
  #include "pages/SensorPages.h"
#endif

#ifdef LORIINI_SCREEN
// After the base's "Pages" and "Inside a page" (7-bit ASCII, each line under ~180px)
static const help_section_t SENSOR_HELP = { "Sensors", {
  { "Plug in",    "own page in a few s" },
  { "Power page", "PWR / BOOT: channel" },
  { "Climate page", "PWR / BOOT: graph" },
  { "Unplugged",  "page goes after 1 min" },
}};

static const help_section_t SENSOR_WEB_HELP = { "Sensors on the web", {
  { "Status page", "values and graphs" },
  { "Device page", "shunt resistors" },
  { "MQTT page",   "Home Assistant" },
}};
#endif

void setup() {
  // Nothing slow before Loriini.begin(): on battery the board stays on only once it latches power
  Loriini.addModule(new CLegacySettings());   // First: imports the previous firmware's settings
  CSensorsModule *sensors = new CSensorsModule();
  Loriini.addModule(sensors);

  #ifdef LORIINI_SCREEN
  // A page per sensor found (the "no sensor" page while there are none), in front of Settings and Help
  Loriini.addPageGroup(new CSensorPages(Loriini.device(), sensors->getSensors()));
  Loriini.addHelpSection(&SENSOR_HELP);
  Loriini.addHelpSection(&SENSOR_WEB_HELP);
  #endif

  Loriini.begin();
}

void loop() {
  Loriini.loop();
}
