#pragma once

#include <Loriini.h>
#include <vector>
#include "sensors/Sensors.h"
#include "sensors/SensorSettings.h"

#ifdef LORIINI_MQTT
  // Values a sensor publishes: voltage / current / power per channel, or the environment values
  #define MQTT_SENSOR_VALUES (POWER_MAX_CHANNELS * 3 > ENV_VALUE_COUNT ? POWER_MAX_CHANNELS * 3 : ENV_VALUE_COUNT)

// A sensor as MQTT sees it, mirrored from CSensors by id. Values are averaged between publishes.
struct mqtt_sensor_t {
  uint16_t id;
  char key[16];          // "<model id>_<address>", e.g. "bme280_76": topic level and entity id prefix
  char label[16];        // "BME280 0x76", entity name prefix
  SensorModel model;
  SensorKind kind;
  uint8_t address;
  uint8_t channels;      // Power: 1-3
  uint8_t values;        // Environment: ENV_BIT mask
  bool online;
  bool seen;             // Still in CSensors at the last sync
  bool announced;        // Availability and discovery sent on this connection
  bool published;        // State sent on this connection
  bool availabilityDirty;
  uint32_t sample;       // Last CSensor::getSample() accumulated
  // Power: index channel * 3 + (voltage, current, power). Environment: index EnvValue.
  double sum[MQTT_SENSOR_VALUES];
  uint32_t n[MQTT_SENSOR_VALUES];
  float last[MQTT_SENSOR_VALUES];     // NAN until known
  bool overRange[POWER_MAX_CHANNELS], lastOverRange[POWER_MAX_CHANNELS];
  bool connected[POWER_MAX_CHANNELS];   // Latest reading's
};
#endif

// The sensors as a Loriini module: CSensors (detection, readings) run from the loop, their shunt
// settings, and what the base shows and sends of them:
//   web    the status page's dashboard (dashboard.js polls /api), /api "sensors", /api/history,
//          the detected sensors on the Device page
//   MQTT   per sensor <base>/<model>_<address>/state and /availability, Home Assistant entities per
//          value (MQTT topics and payloads are what docs/grafana-dashboard.json reads: keep them)
//   sleep  stays awake while no sensor is found; powers them down before deep sleep
class CSensorsModule : public CModule {

public:
  const char* getName() const override { return "Sensors"; }
  void addSettings(CSettings &settings) override;
  void begin(CDevice &device) override;
  void loop() override;

  CSensors& getSensors() { return sensors; }

  #ifdef LORIINI_WIFI
  void webSetup(AsyncWebServer &server) override;
  void printDashboardHtml(Print &out) override;
  void printDeviceHtml(Print &out) override;
  void statusJson(JsonObject json) override;
  #endif

  #ifdef LORIINI_MQTT
  void mqttSample(CMqtt &mqtt) override;
  void mqttConnected(CMqtt &mqtt) override;
  void mqttRediscover(CMqtt &mqtt) override;
  void mqttPublish(CMqtt &mqtt, bool due, bool force) override;
  bool mqttReported() override;
  void mqttEntities(std::function<void(const char *objectId)> f) override;
  void mqttTelemetry(JsonObject json) override;
  #endif

  #ifdef LORIINI_DEEP_SLEEP
  const char* keepAwake() override;
  void powerDown() override { sensors.powerDown(); }
  #endif

private:
  CDevice *device = nullptr;
  CSensors sensors;

  #ifdef LORIINI_WIFI
  void handleHistory(AsyncWebServerRequest *request);
  #endif

  #ifdef LORIINI_MQTT
  std::vector<mqtt_sensor_t> slots;   // The MQTT task's only

  void resetAverages(mqtt_sensor_t &slot);
  void accumulate(mqtt_sensor_t &slot, const CSensor &s);
  void forEachEntity(const mqtt_sensor_t &slot, std::function<void(const mqtt_entity_t&)> f) const;
  void announce(CMqtt &mqtt, mqtt_sensor_t &slot);
  void remove(CMqtt &mqtt, const mqtt_sensor_t &slot);
  void publishAvailability(CMqtt &mqtt, mqtt_sensor_t &slot);
  bool publishState(CMqtt &mqtt, mqtt_sensor_t &slot, bool force);   // True when sent
  #endif
};
