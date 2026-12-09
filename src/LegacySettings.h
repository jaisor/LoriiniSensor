#pragma once

#include <Loriini.h>

// Settings saved by LoriiniSensor before it moved to Loriini Base (a raw EEPROM struct, marker
// "lsens1"), imported once into the base's settings: WiFi, name, time, screen, sound, shunts, MQTT and
// deep sleep carry over an update. Add it first, so it runs before the other modules start and before
// WiFi does. Once imported the old data is invalidated, so a factory reset doesn't bring it back.
class CLegacySettings : public CModule {

public:
  const char* getName() const override { return "Legacy settings"; }
  void begin(CDevice &device) override;
};
