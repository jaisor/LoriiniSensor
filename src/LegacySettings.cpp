#include "LegacySettings.h"

#ifdef ESP8266
  #include <EEPROM.h>
#else
  #include <nvs.h>
#endif

#define LEGACY_START 1   // The factory reset counter was byte 0

// The old layout, byte for byte (raw EEPROM.put of the struct). Blocks after _loaded were added later,
// each valid only with its marker.
struct legacy_configuration_t {
  char wifiSsid[32];
  char wifiPassword[63];
  int8_t wifiPower;
  char ntpServer[128];
  long gmtOffset_sec;
  int daylightOffset_sec;
  char name[128];
  uint8_t screenBrightness;
  char _loaded[7];              // "lsens1"
  uint8_t buzzerVolume;
  char _buzzerLoaded[4];        // "bz1"
  uint8_t _unusedSensorType;
  uint8_t _unusedIna219Address;
  uint16_t ina219ShuntMilliOhm;
  char _sensorLoaded[4];        // "sn1"
  uint16_t ina3221ShuntMilliOhm;
  char _sensor2Loaded[4];       // "sn2"
  char mqttServer[128];
  uint16_t mqttPort;
  char mqttUser[64];
  char mqttPassword[64];
  char mqttTopic[64];
  uint8_t mqttDiscovery;
  uint16_t mqttIntervalSec;
  char _mqttLoaded[4];          // "mq1"
  uint16_t screenSaverSec;
  char _screenSaverLoaded[4];   // "ss1"
  uint16_t deepSleepDurationSec;
  char _sleepLoaded[4];         // "ds1"
};

static bool marked(const char *marker, const char *expected, size_t size) {
  return !strncmp(marker, expected, size);
}

// Text from flash, which may not end
template<size_t N> static String text(const char (&field)[N]) {
  char buffer[N + 1];
  memcpy(buffer, field, N);
  buffer[N] = 0;
  return String(buffer);
}

#ifdef ESP8266

// The EEPROM sector, after the file system
static bool readLegacy(legacy_configuration_t &c) {
  EEPROM.begin(LEGACY_START + sizeof(c));
  EEPROM.get(LEGACY_START, c);
  EEPROM.end();
  return marked(c._loaded, "lsens1", sizeof(c._loaded));
}

static void clearLegacy() {
  EEPROM.begin(LEGACY_START + sizeof(legacy_configuration_t));
  EEPROM.write(LEGACY_START + offsetof(legacy_configuration_t, _loaded), 0);
  EEPROM.commit();
  EEPROM.end();
}

#else

// The ESP32's EEPROM library keeps it as a blob in NVS (namespace and key "eeprom"). Read without the
// library, which would create the blob when there's none.
static bool readLegacy(legacy_configuration_t &c) {
  nvs_handle_t handle;
  if (nvs_open("eeprom", NVS_READONLY, &handle) != ESP_OK) return false;
  size_t size = 0;
  bool ok = nvs_get_blob(handle, "eeprom", nullptr, &size) == ESP_OK && size > LEGACY_START;
  if (ok) {
    uint8_t *blob = (uint8_t*)malloc(size);
    ok = blob && nvs_get_blob(handle, "eeprom", blob, &size) == ESP_OK;
    if (ok) memcpy(&c, blob + LEGACY_START, std::min(size - LEGACY_START, sizeof(c)));
    free(blob);
  }
  nvs_close(handle);
  return ok && marked(c._loaded, "lsens1", sizeof(c._loaded));
}

static void clearLegacy() {
  nvs_handle_t handle;
  if (nvs_open("eeprom", NVS_READWRITE, &handle) != ESP_OK) return;
  nvs_erase_all(handle);
  nvs_commit(handle);
  nvs_close(handle);
}

#endif

void CLegacySettings::begin(CDevice &device) {
  legacy_configuration_t c = {};
  if (!readLegacy(c)) {
    return;
  }

  Log.noticeln("Importing the settings of the previous firmware");
  JsonDocument doc;
  doc["name"] = text(c.name);
  doc["wifiSsid"] = text(c.wifiSsid);
  doc["wifiPassword"] = text(c.wifiPassword);
  doc["wifiPower"] = c.wifiPower;
  doc["ntpServer"] = text(c.ntpServer);
  doc["gmtOffset_sec"] = c.gmtOffset_sec;
  doc["screenBrightness"] = c.screenBrightness;
  if (marked(c._buzzerLoaded, "bz1", 4)) doc["buzzerVolume"] = c.buzzerVolume;
  if (marked(c._sensorLoaded, "sn1", 4)) doc["ina219ShuntMilliOhm"] = c.ina219ShuntMilliOhm;
  if (marked(c._sensor2Loaded, "sn2", 4)) doc["ina3221ShuntMilliOhm"] = c.ina3221ShuntMilliOhm;
  if (marked(c._mqttLoaded, "mq1", 4)) {
    doc["mqttServer"] = text(c.mqttServer);
    doc["mqttPort"] = c.mqttPort;
    doc["mqttUser"] = text(c.mqttUser);
    doc["mqttPassword"] = text(c.mqttPassword);
    doc["mqttTopic"] = text(c.mqttTopic);
    doc["mqttDiscovery"] = c.mqttDiscovery != 0;
    doc["mqttIntervalSec"] = c.mqttIntervalSec;
  }
  if (marked(c._screenSaverLoaded, "ss1", 4)) doc["screenSaverSec"] = c.screenSaverSec;
  if (marked(c._sleepLoaded, "ds1", 4)) doc["deepSleepDurationSec"] = c.deepSleepDurationSec;

  // One at a time, so a value that's rejected (or a setting this build doesn't have) leaves the rest
  CSettings &settings = CONFIG_settings();
  uint8_t imported = 0;
  for (JsonPairConst kv : doc.as<JsonObjectConst>()) {
    CSetting *setting = settings.find(kv.key().c_str());
    if (!setting) continue;
    String error;
    if (setting->fromJson(kv.value(), error)) {
      imported++;
    } else {
      Log.warningln("Previous setting %s not imported: %s", setting->key, error.c_str());
    }
  }
  CONFIG_save();
  clearLegacy();
  Log.noticeln("Imported %u settings, WiFi network '%s'", imported, configuration.wifiSsid);
}
