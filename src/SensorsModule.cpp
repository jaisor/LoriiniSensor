#include "SensorsModule.h"

#ifdef LORIINI_WIFI
  #include "web/DashboardAssets.h"
#endif

sensor_settings_t sensorSettings;

void CSensorsModule::addSettings(CSettings &s) {
  // Used from the next reading on
  s.group("\xF0\x9F\x94\x8C Power monitors");   // electric plug emoji
  s.addInt("ina219ShuntMilliOhm", "INA219 shunt resistor", &sensorSettings.ina219ShuntMilliOhm, 1,
    INA_MAX_SHUNT_MOHM, INA219_DEFAULT_SHUNT_MOHM,
    "Common breakout boards have an R100 (100 milliohm) shunt: up to 3.2A at 0.1mA steps").unitLabel("milliohm");
  s.addInt("ina3221ShuntMilliOhm", "INA3221 shunt resistors (all channels)", &sensorSettings.ina3221ShuntMilliOhm, 1,
    INA_MAX_SHUNT_MOHM, INA3221_DEFAULT_SHUNT_MOHM,
    "Common boards have R100 (100 milliohm) shunts: up to 1.6A at 0.4mA steps").unitLabel("milliohm");
}

void CSensorsModule::begin(CDevice &device) {
  this->device = &device;
  sensors.begin();   // The base started the I2C bus
}

void CSensorsModule::loop() {
  if (sensors.loop()) {
    device->dataChanged();   // Added, dropped, offline or back: the screen redraws
  }
}

#ifdef LORIINI_DEEP_SLEEP
// Nothing to report: stays awake, scanning for a sensor to be plugged in, rather than waking only to
// find none again
const char* CSensorsModule::keepAwake() {
  return sensors.getCount() ? nullptr : "no sensors found";
}
#endif

// Web -------------------------------------------------------------------------------------------

#ifdef LORIINI_WIFI

// One sensor as JSON: what it is, whether it answers, and its latest values
static void sensorToJson(const CSensor &s, JsonObject o) {
  o["id"] = s.getId();
  o["model"] = SENSOR_modelId(s.getModel());
  o["name"] = s.getName();
  o["address"] = s.getAddress();
  o["kind"] = s.getKind() == SensorKind::POWER ? "power" : "environment";
  o["status"] = s.isOnline() ? "ok" : "offline";
  if (!s.hasValues()) return;
  if (s.getKind() == SensorKind::POWER) {
    const CPowerSensor &p = static_cast<const CPowerSensor&>(s);
    JsonArray channels = o["channels"].to<JsonArray>();
    for (uint8_t ch = 0; ch < p.getChannelCount(); ch++) {
      const power_reading_t &r = p.getReading(ch);
      JsonObject c = channels.add<JsonObject>();
      c["voltage_v"] = r.voltage;
      c["current_a"] = r.current;
      c["power_w"] = r.power;
      c["over_range"] = r.overRange;
      c["connected"] = r.connected;
    }
  } else {
    const CEnvSensor &e = static_cast<const CEnvSensor&>(s);
    for (uint8_t i = 0; i < ENV_VALUE_COUNT; i++) {
      const EnvValue v = (EnvValue)i;
      if (e.has(v) && !isnan(e.get(v))) {
        o[SENSOR_envValueId(v)] = e.get(v);
      }
    }
  }
}

void CSensorsModule::webSetup(AsyncWebServer &server) {
  server.on("/dashboard.css", HTTP_GET, [](AsyncWebServerRequest *request) {
    WEB_sendStatic(request, "text/css; charset=UTF-8", cssDashboard);
  });
  server.on("/dashboard.js", HTTP_GET, [](AsyncWebServerRequest *request) {
    WEB_sendStatic(request, "text/javascript; charset=UTF-8", jsDashboard);
  });
  server.on("/api/history", HTTP_GET, [this](AsyncWebServerRequest *request) { handleHistory(request); });
}

void CSensorsModule::printDashboardHtml(Print &out) {
  out.printf_P(htmlDashboard, CONFIG_getVersionShort(), (int)I2C_SDA, (int)I2C_SCL, CONFIG_getVersionShort());
}

void CSensorsModule::printDeviceHtml(Print &out) {
  String list;
  sensors.forEach([&list](const CSensor &s) {
    char item[64];
    snprintf(item, sizeof(item), "<kbd>%s 0x%02X%s</kbd> ", s.getName(), s.getAddress(), s.isOnline() ? "" : " (offline)");
    list += item;
  });
  if (!list.length()) {
    list = "<kbd>none found</kbd>";
  }
  out.printf_P(htmlDeviceSensors, list.c_str(), (int)I2C_SDA, (int)I2C_SCL);
}

void CSensorsModule::statusJson(JsonObject json) {
  JsonArray list = json["sensors"].to<JsonArray>();
  sensors.forEach([&list](const CSensor &s) {
    sensorToJson(s, list.add<JsonObject>());
  });
}

// A JSON array of count values, at(i) oldest first, null where unknown. Written straight out rather
// than through a JsonDocument, which would take several times the RAM (the ESP8266 has little).
template<typename F>
static void printSeries(Print &p, uint8_t count, uint8_t digits, F at) {
  p.print('[');
  for (uint8_t i = 0; i < count; i++) {
    if (i) p.print(',');
    const float v = at(i);
    if (isnan(v) || isinf(v)) {
      p.print("null");
    } else {
      p.print(v, digits);
    }
  }
  p.print(']');
}

static unsigned long historyAge(unsigned long age) {
  return (long)age < 0 ? 0 : age;   // The loop may have added a point since millis() was read
}

// The graph history the device keeps for one sensor, for the status page to start its graphs with:
// {"id", "step_ms" (between points), "age_ms" (of the newest point), and the points, oldest first:
// "channels": [{"current_a": [...]}, ...] (power: only the current is kept) or
// "values": {"temperature_c": [...], ...} (environment)}
void CSensorsModule::handleHistory(AsyncWebServerRequest *request) {
  Log.traceln("handleHistory");
  if (!request->hasParam("id")) {
    request->send(400, "text/plain", "id missing");
    return;
  }
  const uint16_t id = (uint16_t)request->getParam("id")->value().toInt();
  AsyncResponseStream *response = request->beginResponseStream("application/json; charset=UTF-8", 1024);
  bool found = false;
  sensors.forEach([&](const CSensor &s) {
    if (found || s.getId() != id) return;
    found = true;
    const unsigned long now = millis();
    response->printf("{\"id\":%u,", (unsigned)id);
    if (s.getKind() == SensorKind::POWER) {
      const CPowerSensor &p = static_cast<const CPowerSensor&>(s);
      const uint8_t n = p.getHistoryCount();
      response->printf("\"step_ms\":%u,\"age_ms\":%lu,\"channels\":[", (unsigned)POWER_PUBLISH_MS,
        n ? historyAge(p.getHistoryAge(now)) : 0UL);
      for (uint8_t ch = 0; ch < p.getChannelCount(); ch++) {
        response->print(ch ? ",{\"current_a\":" : "{\"current_a\":");
        printSeries(*response, n, 5, [&](uint8_t i) { return p.getHistory(ch, i); });
        response->print('}');
      }
      response->print("]}");
    } else {
      const CEnvSensor &e = static_cast<const CEnvSensor&>(s);
      const uint8_t n = e.getHistoryCount();
      response->printf("\"step_ms\":%u,\"age_ms\":%lu,\"values\":{", (unsigned)ENV_HISTORY_MS,
        n ? historyAge(e.getHistoryAge(now)) : 0UL);
      bool first = true;
      for (uint8_t i = 0; i < ENV_VALUE_COUNT; i++) {
        const EnvValue v = (EnvValue)i;
        if (!e.has(v)) continue;
        response->printf("%s\"%s\":", first ? "" : ",", SENSOR_envValueId(v));
        first = false;
        printSeries(*response, n, v == EnvValue::GAS ? 0 : 2, [&](uint8_t k) { return e.getHistory(v, k); });
      }
      response->print("}}");
    }
  });
  if (!found) {
    response->setCode(404);
    response->print("{\"error\":\"no such sensor\"}");
  }
  request->send(response);
}

#endif
