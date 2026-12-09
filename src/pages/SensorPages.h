#pragma once

#include <Loriini.h>

#ifdef LORIINI_SCREEN

#include "sensors/Sensors.h"

// The carousel's sensor pages: one per sensor CSensors has, in its order, or CNoSensorPage while there
// are none. Follows CSensors::getListRevision(): the pages of sensors still there are kept, new sensors
// get one, and the home screen drops the pages of sensors that are gone.
class CSensorPages : public CPageGroup {

public:
  CSensorPages(CDevice &device, const CSensors &sensors) : device(device), sensors(sensors) {}

  uint32_t getRevision() const override { return sensors.getListRevision(); }
  void getPages(const std::vector<CPage*> &current, std::vector<CPage*> &next) override;

private:
  CDevice &device;
  const CSensors &sensors;
  CPage *noSensors = nullptr;   // The "none found" page while it's in the carousel
};

#endif
