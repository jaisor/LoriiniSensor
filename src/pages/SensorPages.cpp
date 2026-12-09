#include "pages/SensorPages.h"

#ifdef LORIINI_SCREEN

#include "pages/PowerPage.h"
#include "pages/EnvPage.h"
#include "pages/NoSensorPage.h"

// From the loop, like CSensors::loop(), the only place its list changes: no lock needed
void CSensorPages::getPages(const std::vector<CPage*> &current, std::vector<CPage*> &next) {
  for (uint8_t i = 0; i < sensors.getCount(); i++) {
    const CSensor *s = sensors.get(i);
    CPage *page = nullptr;
    for (CPage *p : current) {
      if (p != noSensors && static_cast<CSensorPage*>(p)->getSensorId() == s->getId()) {
        page = p;
        break;
      }
    }
    if (!page) {
      if (s->getKind() == SensorKind::POWER) {
        page = new CPowerPage(device, sensors, *static_cast<const CPowerSensor*>(s));
      } else {
        page = new CEnvPage(device, sensors, *static_cast<const CEnvSensor*>(s));
      }
    }
    next.push_back(page);
  }

  if (next.empty()) {
    if (!noSensors) {
      noSensors = new CNoSensorPage(device);
    }
    next.push_back(noSensors);
  } else {
    noSensors = nullptr;   // Left out: the home screen deletes it
  }
}

#endif
