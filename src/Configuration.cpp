#include <Arduino.h>
#include <EEPROM.h>
#include <time.h>
#ifdef ESP8266
  #include <user_interface.h>
#else
  #include <esp_system.h>
#endif
#include <version.h>
#include "Configuration.h"

configuration_t configuration;

// MQTT defaults, also when MQTT isn't compiled in (the fields are in the layout either way)
#ifdef MQTT
  #define CONFIG_MQTT_PORT MQTT_PORT
  #define CONFIG_MQTT_TOPIC MQTT_TOPIC
  #define CONFIG_MQTT_INTERVAL_SEC MQTT_INTERVAL_SEC
  #define CONFIG_MQTT_MAX_INTERVAL_SEC MQTT_MAX_INTERVAL_SEC
#else
  #define CONFIG_MQTT_PORT 1883
  #define CONFIG_MQTT_TOPIC "loriini_sensor"
  #define CONFIG_MQTT_INTERVAL_SEC 10
  #define CONFIG_MQTT_MAX_INTERVAL_SEC 3600
#endif

static_assert(EEPROM_CONFIGURATION_START + sizeof(configuration_t) <= 4096, "configuration_t no longer fits in EEPROM");

#ifdef WEB_LOGGING
  StringPrint logStream;

  void trimLogStream() {
    if (logStream.str().length() > WEB_LOG_MAX_SIZE) {
      // Keep only the most recent half of the buffer
      String s = logStream.str().c_str();
      logStream.str("");
      logStream.print(s.substring(s.length() - WEB_LOG_MAX_SIZE / 2));
    }
  }
#endif

uint8_t EEPROM_initAndCheckFactoryReset() {
  Log.noticeln("Configuration size: %i", sizeof(configuration_t));

  EEPROM.begin(sizeof(configuration_t) + EEPROM_CONFIGURATION_START);
  uint8_t resetCounter = EEPROM.read(EEPROM_FACTORY_RESET);

  Log.noticeln("Factory reset counter: %i", resetCounter);
  Log.noticeln("EEPROM length: %i", EEPROM.length());

  if (CONFIG_wokeFromDeepSleep()) {
    // A sleeping device boots every few minutes: a flash write each time would wear it out
    Log.noticeln("Woke from deep sleep");
    return 0;
  }

  // Bump reset counter
  EEPROM.write(EEPROM_FACTORY_RESET, resetCounter + 1);
  EEPROM.commit();

  return resetCounter;
}

void EEPROM_clearFactoryReset() {
  if (EEPROM.read(EEPROM_FACTORY_RESET) == 0) return;
  EEPROM.write(EEPROM_FACTORY_RESET, 0);
  EEPROM.commit();
}

void EEPROM_saveConfig() {
  Log.info("Saving configuration to EEPROM ... ");
  EEPROM.put(EEPROM_CONFIGURATION_START, configuration);
  EEPROM.commit();
  Log.verboseln("Saved");
}

void EEPROM_loadConfig() {

  configuration = {};
  EEPROM.get(EEPROM_CONFIGURATION_START, configuration);

  Log.noticeln("Configuration loaded: %s", configuration._loaded);

  if (strncmp(configuration._loaded, "lsens1", sizeof(configuration._loaded))) {
    // Blank, or written by other firmware - start from defaults
    Log.infoln("Blank configuration, loading defaults");
    configuration = {};
    strcpy(configuration._loaded, "lsens1");
    strcpy(configuration.name, DEVICE_NAME);
    #ifdef WIFI
      strcpy(configuration.ntpServer, NTP_SERVER);
      configuration.gmtOffset_sec = NTP_GMT_OFFSET_SEC;
      configuration.daylightOffset_sec = NTP_DAYLIGHT_OFFSET_SEC;
      configuration.wifiPower = WIFI_DEFAULT_POWER;
    #endif
    #ifdef SCREEN
      configuration.screenBrightness = SCREEN_BRIGHTNESS;
    #endif
  }

  if (strncmp(configuration._buzzerLoaded, "bz1", sizeof(configuration._buzzerLoaded))) {
    Log.infoln("No buzzer configuration, loading defaults");
    strcpy(configuration._buzzerLoaded, "bz1");
    configuration.buzzerVolume = BUZZER_VOLUME;
  }
  if (configuration.buzzerVolume > 100) {
    Log.verboseln("Invalid buzzerVolume");
    configuration.buzzerVolume = BUZZER_VOLUME;
  }

  if (strncmp(configuration._sensorLoaded, "sn1", sizeof(configuration._sensorLoaded))) {
    Log.infoln("No sensor configuration, loading defaults");
    strcpy(configuration._sensorLoaded, "sn1");
    configuration.ina219ShuntMilliOhm = INA219_DEFAULT_SHUNT_MOHM;
  }
  if (configuration.ina219ShuntMilliOhm == 0 || configuration.ina219ShuntMilliOhm > INA_MAX_SHUNT_MOHM) {
    Log.verboseln("Invalid ina219ShuntMilliOhm");
    configuration.ina219ShuntMilliOhm = INA219_DEFAULT_SHUNT_MOHM;
  }

  if (strncmp(configuration._sensor2Loaded, "sn2", sizeof(configuration._sensor2Loaded))) {
    Log.infoln("No INA3221 configuration, loading defaults");
    strcpy(configuration._sensor2Loaded, "sn2");
    configuration.ina3221ShuntMilliOhm = INA3221_DEFAULT_SHUNT_MOHM;
  }
  if (configuration.ina3221ShuntMilliOhm == 0 || configuration.ina3221ShuntMilliOhm > INA_MAX_SHUNT_MOHM) {
    Log.verboseln("Invalid ina3221ShuntMilliOhm");
    configuration.ina3221ShuntMilliOhm = INA3221_DEFAULT_SHUNT_MOHM;
  }

  if (strncmp(configuration._mqttLoaded, "mq1", sizeof(configuration._mqttLoaded))) {
    Log.infoln("No MQTT configuration, loading defaults");
    strcpy(configuration._mqttLoaded, "mq1");
    strcpy(configuration.mqttServer, "");
    configuration.mqttPort = CONFIG_MQTT_PORT;
    strcpy(configuration.mqttUser, "");
    strcpy(configuration.mqttPassword, "");
    strcpy(configuration.mqttTopic, CONFIG_MQTT_TOPIC);
    configuration.mqttDiscovery = true;
    configuration.mqttIntervalSec = CONFIG_MQTT_INTERVAL_SEC;
  }
  configuration.mqttServer[sizeof(configuration.mqttServer) - 1] = '\0';
  configuration.mqttUser[sizeof(configuration.mqttUser) - 1] = '\0';
  configuration.mqttPassword[sizeof(configuration.mqttPassword) - 1] = '\0';
  configuration.mqttTopic[sizeof(configuration.mqttTopic) - 1] = '\0';
  if (configuration.mqttPort == 0) {
    configuration.mqttPort = CONFIG_MQTT_PORT;
  }
  if (!strlen(configuration.mqttTopic)) {
    strcpy(configuration.mqttTopic, CONFIG_MQTT_TOPIC);
  }
  if (configuration.mqttIntervalSec == 0 || configuration.mqttIntervalSec > CONFIG_MQTT_MAX_INTERVAL_SEC) {
    Log.verboseln("Invalid mqttIntervalSec");
    configuration.mqttIntervalSec = CONFIG_MQTT_INTERVAL_SEC;
  }

  if (strncmp(configuration._screenSaverLoaded, "ss1", sizeof(configuration._screenSaverLoaded))) {
    Log.infoln("No screen saver configuration, loading defaults");
    strcpy(configuration._screenSaverLoaded, "ss1");
    configuration.screenSaverSec = SCREEN_SAVER_SEC;
  }
  if (!CONFIG_isValidScreenSaver(configuration.screenSaverSec)) {
    Log.verboseln("Invalid screenSaverSec");
    configuration.screenSaverSec = SCREEN_SAVER_SEC;
  }

  if (strncmp(configuration._sleepLoaded, "ds1", sizeof(configuration._sleepLoaded))) {
    Log.infoln("No deep sleep configuration, loading defaults");
    strcpy(configuration._sleepLoaded, "ds1");
    configuration.deepSleepDurationSec = 0;
  }
  if (!CONFIG_isValidSleep(configuration.deepSleepDurationSec)) {
    Log.verboseln("Invalid deepSleepDurationSec");
    configuration.deepSleepDurationSec = 0;
  }

  // Strings come straight from flash, make sure they end
  configuration.name[sizeof(configuration.name) - 1] = '\0';
  if (!strlen(configuration.name)) {
    strcpy(configuration.name, DEVICE_NAME);
  }

#ifdef WIFI
  configuration.wifiSsid[sizeof(configuration.wifiSsid) - 1] = '\0';
  configuration.wifiPassword[sizeof(configuration.wifiPassword) - 1] = '\0';
  configuration.ntpServer[sizeof(configuration.ntpServer) - 1] = '\0';
  for (const char *p = configuration.wifiSsid; *p; p++) {
    if (!isAscii(*p)) {
      Log.verboseln("Bad SSID, clearing: %s", configuration.wifiSsid);
      strcpy(configuration.wifiSsid, "");
      break;
    }
  }
#endif

#ifdef SCREEN
  if (configuration.screenBrightness < SCREEN_MIN_BRIGHTNESS || configuration.screenBrightness > 100) {
    Log.verboseln("Invalid screenBrightness");
    configuration.screenBrightness = SCREEN_BRIGHTNESS;
  }
#endif

  Log.noticeln("Device name: %s", configuration.name);
  Log.noticeln("Version: %s", VERSION);
}

void EEPROM_wipe() {
  Log.warningln("Wiping configuration with size %i!", EEPROM.length());
  for (uint16_t i = 0; i < EEPROM.length(); i++) {
    EEPROM.write(i, 0);
  }
  EEPROM.commit();
}

// The last three bytes of the MAC address
uint32_t CONFIG_getDeviceId() {
#ifdef ESP8266
  return ESP.getChipId();
#else
  uint32_t chipId = 0;
  for (int i = 0; i < 17; i = i + 8) {
    chipId |= ((ESP.getEfuseMac() >> (40 - i)) & 0xff) << i;
  }
  return chipId;
#endif
}

String CONFIG_getChipModel() {
#ifdef ESP8266
  return "ESP8266";
#else
  return ESP.getChipModel();
#endif
}

uint8_t CONFIG_getChipRevision() {
#ifdef ESP8266
  return 0;
#else
  return ESP.getChipRevision();
#endif
}

uint32_t CONFIG_getFlashChipSize() {
#ifdef ESP8266
  return ESP.getFlashChipRealSize();
#else
  return ESP.getFlashChipSize();
#endif
}

uint32_t CONFIG_getHeapSize() {
#ifdef ESP8266
  return 80 * 1024;   // DRAM; the SDK keeps part of it
#else
  return ESP.getHeapSize();
#endif
}

uint32_t CONFIG_getPsramSize() {
#ifdef ESP8266
  return 0;
#else
  return ESP.getPsramSize();
#endif
}

uint32_t CONFIG_getFreePsram() {
#ifdef ESP8266
  return 0;
#else
  return ESP.getFreePsram();
#endif
}

bool CONFIG_wokeFromDeepSleep() {
#ifdef ESP8266
  return ESP.getResetInfoPtr()->reason == REASON_DEEP_SLEEP_AWAKE;
#else
  return esp_reset_reason() == ESP_RST_DEEPSLEEP;
#endif
}

const uint16_t SLEEP_PRESETS[] = { 0, 30, 60, 120, 300, 600, 900, 1800, 3600 };
const uint8_t SLEEP_PRESET_COUNT = sizeof(SLEEP_PRESETS) / sizeof(SLEEP_PRESETS[0]);

bool CONFIG_isValidSleep(long sec) {
  return sec == 0 || (sec >= SLEEP_MIN_SEC && sec <= SLEEP_MAX_SEC);
}

static unsigned long tMillisUp = millis();
unsigned long CONFIG_getUpTime() {
  return millis() - tMillisUp;
}

const uint16_t SCREEN_SAVER_PRESETS[] = { 0, 15, 30, 60, 120, 300, 600, 900, 1800, 3600 };
const uint8_t SCREEN_SAVER_PRESET_COUNT = sizeof(SCREEN_SAVER_PRESETS) / sizeof(SCREEN_SAVER_PRESETS[0]);

bool CONFIG_isValidScreenSaver(long sec) {
  return sec == 0 || (sec >= SCREEN_SAVER_MIN_SEC && sec <= SCREEN_SAVER_MAX_SEC);
}

void CONFIG_formatDuration(uint16_t sec, char *out, size_t size) {
  if (sec == 0) {
    strlcpy(out, "Off", size);
  } else if (sec % 3600 == 0) {
    snprintf(out, size, "%u h", sec / 3600);
  } else if (sec % 60 == 0) {
    snprintf(out, size, "%u min", sec / 60);
  } else {
    snprintf(out, size, "%u s", sec);
  }
}

bool CONFIG_isTimeSynced() {
  // The clock starts at the epoch; anything after late 2023 came from an NTP answer
  return time(nullptr) > 1700000000;
}

bool CONFIG_getLocalTime(struct tm *info) {
  if (!CONFIG_isTimeSynced()) return false;
  time_t now = time(nullptr);
  localtime_r(&now, info);
  return true;
}

#ifdef WIFI
void CONFIG_applyTimezone() {
  const char *tz = CONFIG_getTzString(configuration.gmtOffset_sec);
#ifdef ESP8266
  configTime(tz, configuration.ntpServer);
#else
  configTzTime(tz, configuration.ntpServer);
#endif
}
#endif

// { gmtOffset_sec, POSIX TZ string, human-readable label }
const timezone_entry_t TIMEZONES[] = {
  { -43200, "UTC12",                              "(UTC-12:00) Baker Island" },
  { -39600, "SST11",                              "(UTC-11:00) American Samoa" },
  { -36000, "HST10",                              "(UTC-10:00) Hawaii" },
  { -32400, "AKST9AKDT,M3.2.0,M11.1.0",           "(UTC-09:00) Alaska" },
  { -28800, "PST8PDT,M3.2.0,M11.1.0",             "(UTC-08:00) Pacific Time (US & Canada)" },
  { -25200, "MST7MDT,M3.2.0,M11.1.0",             "(UTC-07:00) Mountain Time (US & Canada)" },
  { -21600, "CST6CDT,M3.2.0,M11.1.0",             "(UTC-06:00) Central Time (US & Canada)" },
  { -18000, "EST5EDT,M3.2.0,M11.1.0",             "(UTC-05:00) Eastern Time (US & Canada)" },
  { -14400, "AST4ADT,M3.2.0,M11.1.0",             "(UTC-04:00) Atlantic Time (Canada)" },
  { -12600, "NST3:30NDT,M3.2.0,M11.1.0",          "(UTC-03:30) Newfoundland" },
  { -10800, "BRT3",                               "(UTC-03:00) Buenos Aires, Brasilia" },
  {  -7200, "FNT2",                               "(UTC-02:00) Mid-Atlantic" },
  {  -3600, "AZOT1AZOST,M3.5.0/0,M10.5.0/1",      "(UTC-01:00) Azores" },
  {      0, "GMT0",                               "(UTC+00:00) GMT / London, Dublin" },
  {   3600, "CET-1CEST,M3.5.0,M10.5.0/3",         "(UTC+01:00) Central European Time" },
  {   7200, "EET-2EEST,M3.5.0/3,M10.5.0/4",       "(UTC+02:00) Eastern European Time" },
  {  10800, "MSK-3",                              "(UTC+03:00) Moscow, Istanbul" },
  {  12600, "IRST-3:30IRDT,J79/24,J263/24",       "(UTC+03:30) Tehran" },
  {  14400, "GST-4",                              "(UTC+04:00) Dubai, Baku" },
  {  16200, "AFT-4:30",                           "(UTC+04:30) Kabul" },
  {  18000, "PKT-5",                              "(UTC+05:00) Karachi, Tashkent" },
  {  19800, "IST-5:30",                           "(UTC+05:30) Mumbai, New Delhi" },
  {  20700, "NPT-5:45",                           "(UTC+05:45) Kathmandu" },
  {  21600, "BST-6",                              "(UTC+06:00) Dhaka, Almaty" },
  {  23400, "MMT-6:30",                           "(UTC+06:30) Yangon" },
  {  25200, "ICT-7",                              "(UTC+07:00) Bangkok, Jakarta" },
  {  28800, "CST-8",                              "(UTC+08:00) Beijing, Singapore, Perth" },
  {  32400, "JST-9",                              "(UTC+09:00) Tokyo, Seoul" },
  {  34200, "ACST-9:30ACDT,M10.1.0,M4.1.0/3",     "(UTC+09:30) Adelaide, Darwin" },
  {  36000, "AEST-10AEDT,M10.1.0,M4.1.0/3",       "(UTC+10:00) Sydney, Melbourne" },
  {  39600, "SBT-11",                             "(UTC+11:00) Solomon Islands" },
  {  43200, "NZST-12NZDT,M9.5.0,M4.1.0/3",        "(UTC+12:00) Auckland, Fiji" },
  {  46800, "TOT-13",                             "(UTC+13:00) Tonga, Samoa" },
};
const int TIMEZONE_COUNT = sizeof(TIMEZONES) / sizeof(TIMEZONES[0]);

const char* CONFIG_getTzString(long gmtOffset_sec) {
  for (int i = 0; i < TIMEZONE_COUNT; i++) {
    if (TIMEZONES[i].offset == gmtOffset_sec) {
      return TIMEZONES[i].posix;
    }
  }
  // Offsets not in the table: POSIX signs are inverted
  static char tzStr[16];
  snprintf(tzStr, sizeof(tzStr), "UTC%+ld", -gmtOffset_sec / 3600);
  return tzStr;
}
