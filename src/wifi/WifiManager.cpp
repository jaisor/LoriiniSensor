#include <Arduino.h>
#include <WiFiClient.h>
#include <time.h>
#include <ElegantOTAPro.h>
#include <StreamUtils.h>
#include <AsyncJson.h>
#include <version.h>
#include "Configuration.h"
#include "wifi/WifiManager.h"
#include "wifi/HTMLAssets.h"
#include "Device.h"

#define MAX_CONNECT_TIMEOUT_MS 15000 // Time to connect before retrying / creating its own AP
#define RSSI_UPDATE_MS 5000
#define AP_REBOOT_IDLE_MS 60000      // In AP mode with a network configured, reboot to retry it after this long without clients
#define DNS_PORT 53
#define WIFI_SCAN_MAX_AGE_MS 30000   // The WiFi page asks for a new scan when the last one is older
#define WIFI_SCAN_TIMEOUT_MS 15000   // A scan that hasn't finished by then is given up on
// Transmit power (0.25 dBm steps) to retry at when authentication fails: many ESP32-C3 boards (the C3 SuperMini
// especially) distort their signal at high power and fail the handshake with a correct password
#define WIFI_STEP_DOWN_POWER 34      // 8.5 dBm

// Disconnect reasons of a failed authentication / key handshake; the codes are the same in ESP-IDF
// (wifi_err_reason_t) and the ESP8266 SDK: AUTH_EXPIRE, 4WAY_HANDSHAKE_TIMEOUT, AUTH_FAIL, HANDSHAKE_TIMEOUT
static bool isAuthFailure(uint8_t reason) {
  return reason == 2 || reason == 15 || reason == 202 || reason == 204;
}

// For text from outside (network names from a scan) printed into a page or an attribute
static String htmlEscape(const char *text) {
  String out;
  out.reserve(strlen(text) + 8);
  for (const char *c = text; *c; c++) {
    switch (*c) {
      case '&': out += F("&amp;"); break;
      case '<': out += F("&lt;"); break;
      case '>': out += F("&gt;"); break;
      case '"': out += F("&quot;"); break;
      case '\'': out += F("&#39;"); break;
      default: out += *c;
    }
  }
  return out;
}

// Stops joining the network, and the core's own reconnecting, before joining again or starting the AP
static void stopStation() {
  #ifdef ESP8266
  WiFi.disconnect();
  #else
  WiFi.disconnect(false, true);
  #endif
}

const int RSSI_MAX = -50; // define maximum strength of signal in dBm
const int RSSI_MIN = -100; // define minimum strength of signal in dBm

#ifdef MQTT
static void setMqttBaseTopic(char *dst, size_t size, String topic);
#endif

int dBmtoPercentage(int dBm) {
  if (dBm <= RSSI_MIN) return 0;
  if (dBm >= RSSI_MAX) return 100;
  return 2 * (dBm + 100);
}

#ifdef SENSORS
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
#endif

CWifiManager::CWifiManager(CDevice *device)
: rebootNeeded(false), wifiRetries(0), tMillis(0), tsRssi(0), status(WF_CONNECTING), tsAPReboot(0), device(device)
#ifdef MQTT
, mqtt(device)
#endif
{

  deviceJson["dev_name"] = configuration.name;
  deviceJson["version"] = VERSION;
  deviceJson["version_short"] = VERSION_SHORT;
  deviceJson["board"] = BOARD_NAME;
  deviceJson["chip_model"] = CONFIG_getChipModel();
  deviceJson["chip_revision"] = CONFIG_getChipRevision();
  deviceJson["flash_size_bytes"] = CONFIG_getFlashChipSize();

  strcpy(SSID, configuration.wifiSsid);
  server = new AsyncWebServer(WEB_SERVER_PORT);
  // The settings are in EEPROM: don't write them to the WiFi stack's flash too (on every wake)
  WiFi.persistent(false);
  // Why joining failed: decides the transmit power step-down and goes in the log
  #ifdef ESP8266
  staDisconnectedHandler = WiFi.onStationModeDisconnected([this](const WiFiEventStationModeDisconnected &e) {
    disconnectReason = (uint8_t)e.reason;
  });
  #else
  WiFi.onEvent([this](arduino_event_id_t, arduino_event_info_t info) {
    disconnectReason = (uint8_t)info.wifi_sta_disconnected.reason;
  }, ARDUINO_EVENT_WIFI_STA_DISCONNECTED);
  #endif
  connect();

  #ifdef MQTT
  mqtt.onConfig([this](JsonDocument &json) { applyConfigFromMqtt(json); });
  mqtt.begin();   // Connects once the network is up
  #endif
}

// WiFi.localIP() is 0.0.0.0 while running as a soft AP, so the reachable address has to be
// picked per mode rather than read from localIP() unconditionally.
String CWifiManager::currentIP() {
  return isApMode() ? WiFi.softAPIP().toString() : WiFi.localIP().toString();
}

void CWifiManager::connect() {

  status = WF_CONNECTING;
  strcpy(softAP_SSID, "");
  tMillis = millis();

  uint32_t deviceId = CONFIG_getDeviceId();
  deviceJson["device_id"] = deviceId;
  Log.infoln("Device ID: '%i'", deviceId);

  if (strlen(SSID)) {

    // Join AP from Config
    // The password's length (not the password) tells a mistyped or truncated one apart
    Log.infoln("Connecting to WiFi: '%s' (password of %u characters) at %D dBm", SSID,
      (unsigned)strlen(configuration.wifiPassword), txPower() / 4.0);
    if (device) {
      device->setNetworkInfo(SSID, "");
      if (device->getState() != DeviceState::WIFI_OFFLINE) {
        device->setState(DeviceState::WIFI_CONNECTING);
      }
    }
    disconnectReason = 0;
    WiFi.mode(WIFI_STA);
    WiFi.begin(SSID, configuration.wifiPassword);
    applyTxPower();
    // Modem sleep (the default) misses ARP requests and incoming connections between beacons
    #ifdef ESP8266
    WiFi.setSleepMode(WIFI_NONE_SLEEP);
    #else
    WiFi.setSleep(false);
    #endif

  } else {

    // Create AP using fallback and chip ID
    snprintf(softAP_SSID, sizeof(softAP_SSID), "%s_%u", WIFI_FALLBACK_SSID, deviceId);
    Log.infoln("Creating WiFi: '%s' / '%s'", softAP_SSID, WIFI_FALLBACK_PASS);

    if (WiFi.softAP(softAP_SSID, WIFI_FALLBACK_PASS)) {
      wifiRetries = 0;
      tsAPReboot = millis();
      Log.infoln("Wifi AP '%s' created, listening on '%s'", softAP_SSID, WiFi.softAPIP().toString().c_str());
      if (!dns) {
        dns = new DNSServer();
        dns->setErrorReplyCode(DNSReplyCode::NoError);
        dns->start(DNS_PORT, "*", WiFi.softAPIP());
      }
      if (device) {
        device->setNetworkInfo(softAP_SSID, WiFi.softAPIP().toString().c_str(), WIFI_FALLBACK_PASS);
      }
    } else {
      Log.errorln("Wifi AP failed");
    }
  }
}

// configuration.wifiPower is in 0.25 dBm steps (78 = 19.5 dBm)
int8_t CWifiManager::txPower() {
  return txPowerStepDown ? min(configuration.wifiPower, (int8_t)WIFI_STEP_DOWN_POWER) : configuration.wifiPower;
}

void CWifiManager::applyTxPower() {
  #ifdef ESP8266
  WiFi.setOutputPower(constrain(txPower(), 0, 82) / 4.0f);
  #else
  wifi_power_t power = WIFI_POWER_19_5dBm; // default
  switch (txPower()) {
    case 76: power = WIFI_POWER_19dBm; break;   // 19dBm
    case 74: power = WIFI_POWER_18_5dBm; break; // 18.5dBm
    case 68: power = WIFI_POWER_17dBm; break;   // 17dBm
    case 60: power = WIFI_POWER_15dBm; break;   // 15dBm
    case 52: power = WIFI_POWER_13dBm; break;   // 13dBm
    case 44: power = WIFI_POWER_11dBm; break;   // 11dBm
    case 34: power = WIFI_POWER_8_5dBm; break;  // 8.5dBm
    case 28: power = WIFI_POWER_7dBm; break;    // 7dBm
    case 20: power = WIFI_POWER_5dBm; break;    // 5dBm
    case 8:  power = WIFI_POWER_2dBm; break;    // 2dBm
    case -4: power = WIFI_POWER_MINUS_1dBm; break; // -1dBm
    default: power = WIFI_POWER_19_5dBm; // 19.5dBm
  }
  WiFi.setTxPower(power);
  #endif
}

void CWifiManager::listen() {

  status = WF_LISTENING;
  wifiRetries = 0;   // A drop later starts a new round of attempts
  if (!serverStarted) {
    serverStarted = true;
    startServer();
  }
  Log.infoln("Web server listening on http://%s:%i", currentIP().c_str(), WEB_SERVER_PORT);

  deviceJson["ip"] = currentIP();
  deviceJson["mac_address"] = WiFi.macAddress();

  if (device) {
    if (isApMode()) {
      device->setNetworkInfo(softAP_SSID, WiFi.softAPIP().toString().c_str(), WIFI_FALLBACK_PASS);
    } else {
      device->setNetworkInfo(WiFi.SSID().c_str(), WiFi.localIP().toString().c_str());
      device->setRssi(WiFi.RSSI());
    }
    device->setState(isApMode() ? DeviceState::WIFI_AP_CREATED : DeviceState::WIFI_CONNECTED);
  }

  // NTP - Using POSIX timezone string for automatic DST handling
  Log.infoln("Configuring time from %s with timezone %s (GMT offset: %l)", configuration.ntpServer,
    CONFIG_getTzString(configuration.gmtOffset_sec), configuration.gmtOffset_sec);
  CONFIG_applyTimezone();
}

// Runs once. The server listens on any address, so it keeps working across WiFi drops; restarting it
// on reconnect fails to bind port 80 while earlier connections are still open or in TIME_WAIT.
void CWifiManager::startServer() {
  // Every request keeps a sleeping device awake for a while (isSleepDue())
  server->addMiddleware([this](AsyncWebServerRequest *request, ArMiddlewareNext next) {
    tsWebActivity = millis();
    next();
  });

  // Web
  server->on("/", HTTP_GET, [this](AsyncWebServerRequest *request) { handleRoot(request); });
  server->on("/style.css", HTTP_GET, [](AsyncWebServerRequest *request) {
    sendAsset(request, "text/css; charset=UTF-8", cssPico);
  });
  server->on("/dashboard.css", HTTP_GET, [](AsyncWebServerRequest *request) {
    sendAsset(request, "text/css; charset=UTF-8", cssDashboard);
  });
  server->on("/dashboard.js", HTTP_GET, [](AsyncWebServerRequest *request) {
    sendAsset(request, "text/javascript; charset=UTF-8", jsDashboard);
  });
  server->on("/favicon.ico", HTTP_GET, [](AsyncWebServerRequest *request){ request->send(404); });

  // Before /wifi, whose handler also matches the paths under it
  server->on("/wifi/scan", HTTP_GET, [this](AsyncWebServerRequest *request) { handleWifiScan(request); });
  server->on("/wifi", HTTP_GET | HTTP_POST, [this](AsyncWebServerRequest *request) { handleWifi(request); });
  server->on("/device", HTTP_GET | HTTP_POST, [this](AsyncWebServerRequest *request) { handleDevice(request); });
  #ifdef MQTT
  server->on("/mqtt", HTTP_GET | HTTP_POST, [this](AsyncWebServerRequest *request) { handleMqtt(request); });
  #endif

  server->on("/factory_reset", HTTP_POST, [this](AsyncWebServerRequest *request) { handleFactoryReset(request); });
  server->on("/reboot", HTTP_POST, [this](AsyncWebServerRequest *request) { handleReboot(request); });
#ifdef WEB_LOGGING
  server->on("/log", HTTP_GET, [](AsyncWebServerRequest *request){
    Log.traceln("handleLog");
    AsyncResponseStream *response = request->beginResponseStream("text/plain; charset=UTF-8", 16384);
    response->println(logStream.str().c_str());
    logStream.str(""); // Clear after reading to free memory
    request->send(response);
  });
#endif
  server->on("/config", HTTP_GET, [this](AsyncWebServerRequest *request) { handleRestAPI_Config(request); });
  AsyncCallbackJsonWebHandler* configHandler = new AsyncCallbackJsonWebHandler("/config", [this](AsyncWebServerRequest *request, JsonVariant &json) {
    String error;
    if (this->updateConfigFromJson(json.as<JsonObject>(), &error)) {
      EEPROM_saveConfig();
      handleRestAPI_Config(request);
      tMillis = millis();
      rebootNeeded = true;
    } else {
      AsyncResponseStream *response = request->beginResponseStream("text/plain; charset=UTF-8", 128);
      response->printf("ERROR: Invalid configuration data: %s", error.c_str());
      response->setCode(400);
      request->send(response);
    }
  });
  server->addHandler(configHandler);

  // Before /api, which also takes the paths under it
  server->on("/api/history", HTTP_GET, [this](AsyncWebServerRequest *request) { handleRestAPI_History(request); });
  server->on("/api", HTTP_GET, [this](AsyncWebServerRequest *request) { handleRestAPI_Status(request); });

  // Captive portal: in setup mode every name resolves here, and whatever page a phone or laptop
  // probes for leads to the WiFi settings
  server->onNotFound([this](AsyncWebServerRequest *request) {
    if (isApMode()) {
      request->redirect(String("http://") + WiFi.softAPIP().toString() + "/wifi");
    } else {
      request->send(404, "text/plain", "Not found");
    }
  });

  server->begin();

  // OTA at /update
  ElegantOTA.begin(server);
  ElegantOTA.onStart([this]() {
    otaActive = true;
    if (device) device->showMessage("Updating firmware", 120000);
  });
  ElegantOTA.onEnd([this](bool success) {
    otaActive = false;
    if (device) device->showMessage(success ? "Update done, rebooting" : "Update failed", 5000);
  });
}

void CWifiManager::loop() {

  ElegantOTA.loop();
  if (dns) {
    dns->processNextRequest();
  }
  #ifdef MQTT
  mqtt.loop();
  #endif

  scanLoop();

  if (rebootNeeded && millis() - tMillis > 300) {
    Log.noticeln("Rebooting...");
    #ifdef MQTT
    mqtt.stop(1000);   // "offline" now rather than when the broker's keep-alive runs out
    #endif
    ESP.restart();
    return;
  }

  if (WiFi.status() == WL_CONNECTED || isApMode()) {
    // WiFi is connected

    if (status != WF_LISTENING) {
      if (isApMode()) {
        Log.noticeln("WiFi AP '%s' ready, IP address: %s", softAP_SSID, WiFi.softAPIP().toString().c_str());
      } else {
        Log.noticeln("WiFi connected to '%s', IP address: %s, gateway: %s, subnet: %s, RSSI: %i dBm, TX power: %D dBm",
          WiFi.SSID().c_str(),
          WiFi.localIP().toString().c_str(),
          WiFi.gatewayIP().toString().c_str(),
          WiFi.subnetMask().toString().c_str(),
          WiFi.RSSI(),
          txPower() / 4.0);
        if (txPowerStepDown && configuration.wifiPower > WIFI_STEP_DOWN_POWER) {
          // Joining at the full power would fail the same way at every boot (and every deep sleep wake)
          Log.noticeln("Joined at %D dBm after authentication failed at %D dBm: saving %D dBm as the WiFi power",
            WIFI_STEP_DOWN_POWER / 4.0, configuration.wifiPower / 4.0, WIFI_STEP_DOWN_POWER / 4.0);
          configuration.wifiPower = WIFI_STEP_DOWN_POWER;
          EEPROM_saveConfig();
        }
      }
      // Start listening for requests
      listen();
      return;
    }

    if (!isApMode() && device && millis() - tsRssi > RSSI_UPDATE_MS) {
      tsRssi = millis();
      device->setRssi(WiFi.RSSI());
    }

    // Set to sleep, the device sleeps instead and retries the network when it wakes
    if (isApMode() && strlen(configuration.wifiSsid) && !sleepEnabled()) {
      if (WiFi.softAPgetStationNum() > 0) {
        tsAPReboot = millis();
      } else if (millis() - tsAPReboot > AP_REBOOT_IDLE_MS) {
        // Reboot if in AP mode and no connected clients, in hope of connecting to real AP
        Log.infoln(F("Rebooting after a minute in AP with no connections"));
        rebootNeeded = true;
      }
    }

  } else if (WiFi.status() == WL_NO_SSID_AVAIL && !isApMode()) {
    // Can't find desired AP
    if (millis() - tMillis > MAX_CONNECT_TIMEOUT_MS) {
      tMillis = millis();
      if (++wifiRetries > 1) {
        Log.warningln("Failed to find previous AP (wifi status %i), create an AP instead", WiFi.status());
        strcpy(SSID, "");
        stopStation();
        connect();
      } else {
        Log.warningln("Can't find previous AP (wifi status %i) trying again attempt: %i", WiFi.status(), wifiRetries);
      }
    }
  } else {
    // WiFi is down
    switch (status) {
      case WF_LISTENING: {
        Log.infoln("Disconnected, reconnecting");
        if (device) {
          device->setState(DeviceState::WIFI_OFFLINE);
        }
        connect();
      } break;
      case WF_CONNECTING: {
        const uint8_t reason = disconnectReason;
        if (strlen(SSID) && isAuthFailure(reason) && !txPowerStepDown && configuration.wifiPower > WIFI_STEP_DOWN_POWER) {
          // Right away, not at the timeout: once is enough to tell
          Log.warningln("Authentication with '%s' failed (reason %u) at %D dBm, retrying at %D dBm",
            SSID, reason, configuration.wifiPower / 4.0, WIFI_STEP_DOWN_POWER / 4.0);
          txPowerStepDown = true;
          tMillis = millis();
          stopStation();
          connect();
        } else if (millis() - tMillis > MAX_CONNECT_TIMEOUT_MS) {
          tMillis = millis();
          if (++wifiRetries > 3) {
            Log.warningln("Connecting failed (wifi status %i, reason %u), create an AP instead", WiFi.status(), reason);
            if (isAuthFailure(reason)) {
              Log.warningln("Authentication kept failing: check the WiFi password, and that the network allows WPA2 on 2.4 GHz");
            }
            strcpy(SSID, "");
            stopStation();
          } else {
            Log.warningln("Connecting to '%s' timed out (wifi status %i, reason %u), attempt %i",
              SSID, WiFi.status(), reason, wifiRetries + 1);
          }
          connect();
        }
      } break;
    } // switch
  }
}

template<typename L> struct scan_guard_t {
  L &l;
  explicit scan_guard_t(L &l) : l(l) { l.lock(); }
  ~scan_guard_t() { l.unlock(); }
};

// Scans in the background (the radio leaves the network's channel for a few seconds) and keeps the
// strongest access point of each network
void CWifiManager::scanLoop() {
  if (scanRunning) {
    const int16_t n = WiFi.scanComplete();
    if (n == WIFI_SCAN_RUNNING && millis() - tsScanStart < WIFI_SCAN_TIMEOUT_MS) {
      return;
    }
    if (n >= 0) {
      wifi_network_t found[WIFI_SCAN_MAX];
      uint8_t count = 0;
      for (int16_t i = 0; i < n; i++) {
        const String ssid = WiFi.SSID(i);
        if (!ssid.length()) {
          continue;   // Hidden
        }
        const int8_t rssi = (int8_t)constrain(WiFi.RSSI(i), -128, 0);
        // The same network's entry, else a free slot, else the weakest one if this is stronger
        int16_t slot = -1;
        for (uint8_t j = 0; j < count; j++) {
          if (!strcmp(found[j].ssid, ssid.c_str())) {
            slot = j;
            break;
          }
        }
        if (slot >= 0) {
          if (rssi <= found[slot].rssi) {
            continue;
          }
        } else if (count < WIFI_SCAN_MAX) {
          slot = count++;
        } else {
          slot = 0;
          for (uint8_t j = 1; j < count; j++) {
            if (found[j].rssi < found[slot].rssi) slot = j;
          }
          if (rssi <= found[slot].rssi) {
            continue;
          }
        }
        strlcpy(found[slot].ssid, ssid.c_str(), sizeof(found[slot].ssid));
        found[slot].rssi = rssi;
        #ifdef ESP8266
        found[slot].open = WiFi.encryptionType(i) == ENC_TYPE_NONE;
        #else
        found[slot].open = WiFi.encryptionType(i) == WIFI_AUTH_OPEN;
        #endif
      }
      // Strongest first
      for (uint8_t i = 1; i < count; i++) {
        const wifi_network_t net = found[i];
        int16_t j = i - 1;
        for (; j >= 0 && found[j].rssi < net.rssi; j--) {
          found[j + 1] = found[j];
        }
        found[j + 1] = net;
      }
      {
        scan_guard_t<decltype(scanLock)> guard(scanLock);
        memcpy(scanResults, found, sizeof(wifi_network_t) * count);
        scanCount = count;
        tsScan = millis();
      }
      Log.infoln("WiFi scan: %i access points, %u networks", n, count);
    } else {
      Log.warningln("WiFi scan failed (%i)", n);
      scan_guard_t<decltype(scanLock)> guard(scanLock);
      tsScan = millis();   // Keeps the last results; the page can ask again
    }
    WiFi.scanDelete();
    scanRunning = false;
    return;
  }

  if (scanRequested && !rebootNeeded) {
    scanRequested = false;
    tsScanStart = millis();
    // Turns the station interface on if only the AP runs. Fails while joining a network.
    const int16_t r = WiFi.scanNetworks(true);
    if (r == WIFI_SCAN_RUNNING || r >= 0) {
      scanRunning = true;
    } else {
      Log.warningln("WiFi scan didn't start (%i)", r);
      scan_guard_t<decltype(scanLock)> guard(scanLock);
      tsScan = millis();
    }
  }
}

// {"scanning": bool, "age_ms": of the results, "networks": [{"ssid", "rssi", "open"}]}, strongest first.
// Starts a scan when the results are older than WIFI_SCAN_MAX_AGE_MS, or with ?refresh.
void CWifiManager::handleWifiScan(AsyncWebServerRequest *request) {
  JsonDocument json;
  {
    scan_guard_t<decltype(scanLock)> guard(scanLock);
    if (request->hasParam("refresh") || !tsScan || millis() - tsScan > WIFI_SCAN_MAX_AGE_MS) {
      if (!scanRunning) {
        scanRequested = true;
      }
    }
    json["age_ms"] = tsScan ? millis() - tsScan : 0;
    JsonArray networks = json["networks"].to<JsonArray>();
    for (uint8_t i = 0; i < scanCount; i++) {
      JsonObject n = networks.add<JsonObject>();
      n["ssid"] = scanResults[i].ssid;
      n["rssi"] = scanResults[i].rssi;
      n["open"] = scanResults[i].open;
    }
  }
  json["scanning"] = scanRequested || scanRunning;
  AsyncResponseStream *response = request->beginResponseStream("application/json");
  response->addHeader("Cache-Control", "no-store");
  serializeJson(json, *response);
  request->send(response);
}

void CWifiManager::handleRoot(AsyncWebServerRequest *request) {
  Log.traceln("handleRoot");

  const network_info_t &net = device->getNetworkInfo();

  String currentTimeStr = "not synchronized";
  struct tm timeinfo;
  if (CONFIG_getLocalTime(&timeinfo)) {
    char timeBuf[64];
    strftime(timeBuf, sizeof(timeBuf), "%A, %B %d %Y %I:%M %p", &timeinfo);
    currentTimeStr = timeBuf;
  }

  unsigned long sec = CONFIG_getUpTime() / 1000;

  String timeRows;
  #ifdef DEEP_SLEEP
  timeRows = "<br/><label>Deep sleep <kbd>";
  if (!configuration.deepSleepDurationSec) {
    timeRows += "off</kbd>";
  } else {
    char duration[16];
    CONFIG_formatDuration(configuration.deepSleepDurationSec, duration, sizeof(duration));
    const char *note = mqtt.isEnabled() ? "kept awake while this page is open" : "not while MQTT is off";
    #ifdef SENSORS
    if (mqtt.isEnabled() && !device->getSensors().getCount()) {
      note = "not while no sensors are found";
    }
    #endif
    timeRows += String("every ") + duration + "</kbd> <small>" + note + "</small>";
  }
  timeRows += "</label>";
  #endif

  char row[96];
  String systemRows;
  #ifdef BATTERY
  snprintf(row, sizeof(row), "<label>Battery <kbd>%.2f V</kbd></label><br/>", device->getBatteryVoltage());
  systemRows += row;
  #endif
  snprintf(row, sizeof(row), "<label>Heap <kbd>%u / %u KB free</kbd></label>",
    (unsigned)(ESP.getFreeHeap() / 1024), (unsigned)(CONFIG_getHeapSize() / 1024));
  systemRows += row;
  if (CONFIG_getPsramSize()) {
    snprintf(row, sizeof(row), "<br/><label>PSRAM <kbd>%u / %u KB free</kbd></label>",
      (unsigned)(CONFIG_getFreePsram() / 1024), (unsigned)(CONFIG_getPsramSize() / 1024));
    systemRows += row;
  }

  AsyncResponseStream *response = request->beginResponseStream("text/html; charset=UTF-8", 6144);
  printHTMLTop(response);
  response->printf_P(htmlMain,
    VERSION, (int)I2C_SDA, (int)I2C_SCL, VERSION,
    deviceStateToString(device->getState()),
    isApMode() ? "Access point" : "Network", net.ssid,
    net.ip,
    isApMode() ? 0 : WiFi.RSSI(), isApMode() ? 0 : dBmtoPercentage(WiFi.RSSI()),
    currentTimeStr.c_str(),
    (unsigned)(sec / 86400), (unsigned)((sec / 3600) % 24), (unsigned)((sec / 60) % 60), (unsigned)(sec % 60),
    timeRows.c_str(),
    systemRows.c_str()
  );
  printHTMLBottom(response);
  request->send(response);
}

void CWifiManager::handleWifi(AsyncWebServerRequest *request) {
  Log.traceln("handleWifi: %i - %s", request->method(), request->methodToString());

  if (request->method() == HTTP_POST) {
    String ssid = request->arg("ssid");
    String password = request->arg("password");
    String wifiPowerStr = request->arg("wifiPower");
    int wifiPower = wifiPowerStr.length() > 0 ? wifiPowerStr.toInt() : WIFI_DEFAULT_POWER;

    AsyncResponseStream *response = request->beginResponseStream("text/html; charset=UTF-8", 2048);
    printHTMLTop(response);
    response->printf("<p>Connecting to '%s' ... see you on the other side!</p>", htmlEscape(ssid.c_str()).c_str());
    printHTMLBottom(response);
    request->send(response);

    ssid.toCharArray(configuration.wifiSsid, sizeof(configuration.wifiSsid));
    password.toCharArray(configuration.wifiPassword, sizeof(configuration.wifiPassword));
    if (password.length() >= sizeof(configuration.wifiPassword)) {
      Log.warningln("WiFi password of %u characters cut to %u", password.length(), sizeof(configuration.wifiPassword) - 1);
    }
    configuration.wifiPower = wifiPower;

    Log.noticeln("Saved config SSID: '%s'", configuration.wifiSsid);
    Log.noticeln("Saved WiFi Power: %i", configuration.wifiPower);

    EEPROM_saveConfig();

    strcpy(SSID, configuration.wifiSsid);
    tMillis = millis();
    rebootNeeded = true;
  } else {
    // WiFi power options with current selection marked
    static const struct { int8_t value; const char *label; } powers[] = {
      {78, "19.5 dBm (max)"}, {76, "19 dBm"}, {74, "18.5 dBm"}, {68, "17 dBm"}, {60, "15 dBm"}, {52, "13 dBm"},
      {44, "11 dBm"}, {34, "8.5 dBm"}, {28, "7 dBm"}, {20, "5 dBm"}, {8, "2 dBm"}, {-4, "-1 dBm (min)"}
    };
    String wifiPowerOptions;
    for (auto &p : powers) {
      wifiPowerOptions += String("<option value='") + p.value + "'" + (configuration.wifiPower == p.value ? " selected" : "")
        + ">" + p.label + "</option>";
    }
    AsyncResponseStream *response = request->beginResponseStream("text/html; charset=UTF-8", 4096);
    printHTMLTop(response);
    response->printf_P(htmlWifi, htmlEscape(configuration.wifiSsid).c_str(), wifiPowerOptions.c_str());
    printHTMLBottom(response);
    request->send(response);
  }
}

// <option>s of a preset list of durations (0 = off), plus value if it isn't one of them (config import)
static String durationOptions(const uint16_t *presets, uint8_t count, uint16_t value) {
  String options;
  bool listed = false;
  for (uint8_t i = 0; i <= count; i++) {
    uint16_t sec;
    if (i < count) {
      sec = presets[i];
    } else if (!listed) {
      sec = value;
    } else {
      break;
    }
    bool selected = sec == value;
    listed |= selected;
    char label[16];
    CONFIG_formatDuration(sec, label, sizeof(label));
    options += String("<option value='") + sec + "'" + (selected ? " selected" : "") + ">" + label + "</option>";
  }
  return options;
}

void CWifiManager::handleDevice(AsyncWebServerRequest *request) {
  Log.traceln("handleDevice: %s", request->methodToString());

  if (request->method() == HTTP_POST) {
    String deviceName = request->arg("deviceName");
    deviceName.trim();
    if (deviceName.length()) {
      strlcpy(configuration.name, deviceName.c_str(), sizeof(configuration.name));
    }
    Log.infoln("Device name: %s", configuration.name);

    if (request->hasArg("timezone")) {
      long newOffset = atol(request->arg("timezone").c_str());
      if (newOffset != configuration.gmtOffset_sec) {
        configuration.gmtOffset_sec = newOffset;
        Log.infoln("Timezone offset set to: %l", configuration.gmtOffset_sec);
        CONFIG_applyTimezone();
      }
    }

    if (request->hasArg("screenSaverSec")) {
      long sec = request->arg("screenSaverSec").toInt();
      if (CONFIG_isValidScreenSaver(sec)) configuration.screenSaverSec = sec;   // The display restarts its idle time
    }

    if (request->hasArg("buzzerVolume")) {
      long v = request->arg("buzzerVolume").toInt();
      configuration.buzzerVolume = constrain(v, 0, 100);
    }

    // Shunts, used from the next reading on
    if (request->hasArg("ina219ShuntMilliOhm")) {
      long mohm = request->arg("ina219ShuntMilliOhm").toInt();
      if (mohm >= 1 && mohm <= INA_MAX_SHUNT_MOHM) configuration.ina219ShuntMilliOhm = mohm;
    }
    if (request->hasArg("ina3221ShuntMilliOhm")) {
      long mohm = request->arg("ina3221ShuntMilliOhm").toInt();
      if (mohm >= 1 && mohm <= INA_MAX_SHUNT_MOHM) configuration.ina3221ShuntMilliOhm = mohm;
    }

    #ifdef SCREEN
    if (request->hasArg("screenBrightness")) {
      long b = request->arg("screenBrightness").toInt();
      configuration.screenBrightness = constrain(b, SCREEN_MIN_BRIGHTNESS, 100);  // Applied by the display loop
    }
    #endif

    #ifdef DEEP_SLEEP
    if (request->hasArg("deepSleepDurationSec")) {
      long sec = request->arg("deepSleepDurationSec").toInt();
      if (CONFIG_isValidSleep(sec) && sec != configuration.deepSleepDurationSec) {
        configuration.deepSleepDurationSec = sec;
        Log.infoln("Deep sleep: %u s", configuration.deepSleepDurationSec);
        mqtt.reconfigure();   // Discovery again: entities expire with the sleep duration
      }
    }
    #endif

    EEPROM_saveConfig();
    device->configChanged();  // Name and clock on screen

    AsyncResponseStream *response = request->beginResponseStream("text/plain; charset=UTF-8", 64);
    response->print("OK");
    request->send(response);
  } else {

    // Build timezone dropdown options
    String tzOptions;
    for (int i = 0; i < TIMEZONE_COUNT; i++) {
      tzOptions += "<option value='";
      tzOptions += TIMEZONES[i].offset;
      tzOptions += "'";
      if (TIMEZONES[i].offset == configuration.gmtOffset_sec) {
        tzOptions += " selected";
      }
      tzOptions += ">";
      tzOptions += TIMEZONES[i].label;
      tzOptions += "</option>";
    }

    // Detected sensors, as a list
    String sensorList;
    #ifdef SENSORS
    device->getSensors().forEach([&sensorList](const CSensor &s) {
      char item[64];
      snprintf(item, sizeof(item), "<kbd>%s 0x%02X%s</kbd> ", s.getName(), s.getAddress(), s.isOnline() ? "" : " (offline)");
      sensorList += item;
    });
    #endif
    if (!sensorList.length()) {
      sensorList = "<kbd>none found</kbd>";
    }

    AsyncResponseStream *response = request->beginResponseStream("text/html; charset=UTF-8", 8192);
    printHTMLTop(response);
    response->printf_P(htmlDeviceTop,
      BOARD_NAME,
      CONFIG_getChipModel().c_str(), (unsigned)CONFIG_getChipRevision(),
      (unsigned)(CONFIG_getFlashChipSize() / (1024 * 1024)), (unsigned)(CONFIG_getPsramSize() / (1024 * 1024)),
      WiFi.macAddress().c_str(),
      configuration.name, tzOptions.c_str());
    #ifdef SCREEN
    response->printf_P(htmlDeviceScreen, SCREEN_MIN_BRIGHTNESS, configuration.screenBrightness, configuration.screenBrightness,
      durationOptions(SCREEN_SAVER_PRESETS, SCREEN_SAVER_PRESET_COUNT, configuration.screenSaverSec).c_str());
    #endif
    #ifdef BUZZER
    response->printf_P(htmlDeviceSound, configuration.buzzerVolume, configuration.buzzerVolume);
    #endif
    #ifdef DEEP_SLEEP
    response->printf_P(htmlDeviceSleep,
      durationOptions(SLEEP_PRESETS, SLEEP_PRESET_COUNT, configuration.deepSleepDurationSec).c_str(),
      mqtt.isEnabled() ? "" : "<b>Needs an MQTT server (MQTT page): without one the device stays awake.</b>",
      (CMqttManager::baseTopic() + "/config").c_str(),
      #ifdef ESP8266
      "Waking needs GPIO16 (D0) wired to RST."
      #else
      ""
      #endif
      );
    #endif
    response->printf_P(htmlDeviceBottom,
      sensorList.c_str(), (int)I2C_SDA, (int)I2C_SCL,
      (unsigned)configuration.ina219ShuntMilliOhm, (unsigned)configuration.ina3221ShuntMilliOhm,
      configuration.name);
    printHTMLBottom(response);
    request->send(response);
  }
}

void CWifiManager::handleFactoryReset(AsyncWebServerRequest *request) {
  Log.traceln("handleFactoryReset");

  AsyncResponseStream *response = request->beginResponseStream("text/plain; charset=UTF-8", 64);
  response->setCode(200);
  response->print("OK");

  EEPROM_wipe();
  tMillis = millis();
  rebootNeeded = true;

  request->send(response);
}

void CWifiManager::handleReboot(AsyncWebServerRequest *request) {
  Log.traceln("handleReboot");

  AsyncResponseStream *response = request->beginResponseStream("text/plain; charset=UTF-8", 64);
  response->setCode(200);
  response->print("OK");

  tMillis = millis();
  rebootNeeded = true;

  request->send(response);
}

void CWifiManager::fillStatusJson(JsonDocument &json) {
  json.set(deviceJson);  // Static device info
  json["dev_name"] = configuration.name;   // Can change from the web page or MQTT
  const network_info_t &net = device->getNetworkInfo();
  json["state"] = deviceStateToString(device->getState());
  json["ap_mode"] = isApMode();
  json["ssid"] = net.ssid;
  json["ip"] = net.ip;
  if (!isApMode()) {
    json["wifi_rssi"] = WiFi.RSSI();
    json["wifi_percent"] = dBmtoPercentage(WiFi.RSSI());
  }
  #ifdef BATTERY
  json["battery_v"] = device->getBatteryVoltage();
  #endif
  JsonArray sensors = json["sensors"].to<JsonArray>();
  #ifdef SENSORS
  device->getSensors().forEach([&sensors](const CSensor &s) {
    sensorToJson(s, sensors.add<JsonObject>());
  });
  #endif
  #ifdef MQTT
  JsonObject m = json["mqtt"].to<JsonObject>();
  m["enabled"] = mqtt.isEnabled();
  m["connected"] = mqtt.isConnected();
  if (mqtt.isEnabled()) {
    m["state"] = CMqttManager::stateText(mqtt.getStateCode());
    m["base_topic"] = CMqttManager::baseTopic();
  }
  #endif
  #ifdef DEEP_SLEEP
  json["deep_sleep_sec"] = configuration.deepSleepDurationSec;
  #endif
  json["uptime_millis"] = CONFIG_getUpTime();
  json["heap_free"] = ESP.getFreeHeap();
  if (CONFIG_getPsramSize()) {
    json["psram_free"] = CONFIG_getFreePsram();
  }
  json["time_synced"] = CONFIG_isTimeSynced();
  if (CONFIG_isTimeSynced()) {
    time_t now;
    time(&now);
    char buf[sizeof "2011-10-08T07:07:09Z"];
    strftime(buf, sizeof buf, "%FT%TZ", gmtime(&now));
    json["timestamp_iso8601"] = String(buf);
  }
}

void CWifiManager::handleRestAPI_Status(AsyncWebServerRequest *request) {
  Log.traceln("handleRestAPI_Status");
  JsonDocument json;
  fillStatusJson(json);
  AsyncResponseStream *response = request->beginResponseStream("application/json; charset=UTF-8", 2048);
  serializeJson(json, *response);
  request->send(response);
}

#ifdef SENSORS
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
#endif

// The graph history the device keeps for one sensor, for the status page to start its graphs with:
// {"id", "step_ms" (between points), "age_ms" (of the newest point), and the points, oldest first:
// "channels": [{"current_a": [...]}, ...] (power: only the current is kept) or
// "values": {"temperature_c": [...], ...} (environment)}
void CWifiManager::handleRestAPI_History(AsyncWebServerRequest *request) {
  Log.traceln("handleRestAPI_History");
  if (!request->hasParam("id")) {
    request->send(400, "text/plain", "id missing");
    return;
  }
  const uint16_t id = (uint16_t)request->getParam("id")->value().toInt();
  AsyncResponseStream *response = request->beginResponseStream("application/json; charset=UTF-8", 1024);
  bool found = false;
  #ifdef SENSORS
  device->getSensors().forEach([&](const CSensor &s) {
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
  #endif
  if (!found) {
    response->setCode(404);
    response->print("{\"error\":\"no such sensor\"}");
  }
  request->send(response);
}

void CWifiManager::handleRestAPI_Config(AsyncWebServerRequest *request) {
  Log.traceln("handleRestAPI_Config: %s", request->methodToString());

  JsonDocument configJson;
  configJson["name"] = configuration.name;

  #ifdef WIFI
  // The WiFi password is never exported
  configJson["wifiSsid"] = configuration.wifiSsid;
  configJson["wifiPower"] = configuration.wifiPower;
  configJson["ntpServer"] = configuration.ntpServer;
  configJson["gmtOffset_sec"] = configuration.gmtOffset_sec;
  configJson["daylightOffset_sec"] = configuration.daylightOffset_sec;
  #endif

  #ifdef SCREEN
  configJson["screenBrightness"] = configuration.screenBrightness;
  configJson["screenSaverSec"] = configuration.screenSaverSec;
  #endif
  #ifdef BUZZER
  configJson["buzzerVolume"] = configuration.buzzerVolume;
  #endif
  #ifdef DEEP_SLEEP
  configJson["deepSleepDurationSec"] = configuration.deepSleepDurationSec;
  #endif
  configJson["ina219ShuntMilliOhm"] = configuration.ina219ShuntMilliOhm;
  configJson["ina3221ShuntMilliOhm"] = configuration.ina3221ShuntMilliOhm;

  #ifdef MQTT
  // The MQTT password is never exported either
  configJson["mqttServer"] = configuration.mqttServer;
  configJson["mqttPort"] = configuration.mqttPort;
  configJson["mqttUser"] = configuration.mqttUser;
  configJson["mqttTopic"] = configuration.mqttTopic;
  configJson["mqttDiscovery"] = (bool)configuration.mqttDiscovery;
  configJson["mqttIntervalSec"] = configuration.mqttIntervalSec;
  #endif

  AsyncResponseStream *response = request->beginResponseStream("application/json; charset=UTF-8", 1024);
  serializeJson(configJson, *response);
  request->send(response);
}

void CWifiManager::sendAsset(AsyncWebServerRequest *request, const char *type, const char *data) {
  // Served from flash as is
  AsyncWebServerResponse *response = request->beginResponse(200, type, (const uint8_t *)data, strlen_P(data));
  response->addHeader("Cache-Control", "max-age=86400");
  request->send(response);
}

bool CWifiManager::isApMode() {
  return WiFi.getMode() == WIFI_AP || WiFi.getMode() == WIFI_AP_STA;
}

bool CWifiManager::sleepEnabled() {
  #ifdef DEEP_SLEEP
  return configuration.deepSleepDurationSec && mqtt.isEnabled();
  #else
  return false;
  #endif
}

#ifdef DEEP_SLEEP
bool CWifiManager::isSleepDue() {
  if (!sleepEnabled() || rebootNeeded || otaActive) {
    return false;   // Without MQTT nothing would report the readings: stays awake
  }
  const unsigned long now = millis();
  // After power on or a reset there's a minute to reach the web page; a wake goes straight on
  const unsigned long minAwake = CONFIG_wokeFromDeepSleep() ? 0 : SLEEP_AWAKE_AFTER_RESET_MS;
  if (now < minAwake) {
    return false;
  }
  const unsigned long tsWeb = tsWebActivity;
  if (tsWeb && now - tsWeb < SLEEP_WEB_HOLD_MS) {
    return false;
  }
  if (isApMode() && (!strlen(configuration.wifiSsid) || WiFi.softAPgetStationNum() > 0)) {
    return false;   // Being set up
  }
  #ifdef SENSORS
  // Nothing to report: stays awake, scanning for a sensor to be plugged in, rather than waking only to
  // find none again. Before the timeout below too, which would otherwise sleep anyway.
  if (device && !device->getSensors().getCount()) {
    if (!noSensorsHold) {
      noSensorsHold = true;
      Log.noticeln("No sensors found: staying awake until one is");
    }
    return false;
  }
  if (noSensorsHold) {
    noSensorsHold = false;
    Log.noticeln("Sensor found: deep sleep resumes once it's reported");
  }
  #endif
  if (mqtt.hasReported()) {
    return true;
  }
  if (now - minAwake > SLEEP_MAX_AWAKE_MS) {
    Log.warningln("Not reported in %u s (WiFi %s, MQTT: %s), sleeping anyway", (unsigned)(SLEEP_MAX_AWAKE_MS / 1000),
      isApMode() ? "not found" : WiFi.status() == WL_CONNECTED ? "connected" : "connecting",
      CMqttManager::stateText(mqtt.getStateCode()));
    return true;
  }
  return false;
}

void CWifiManager::prepareSleep() {
  mqtt.stop(1000, false);
  delay(100);   // Lets the DISCONNECT go out: without it the broker would publish the last will ("offline")
  WiFi.disconnect(true);
  WiFi.mode(WIFI_OFF);
}
#endif

void CWifiManager::printHTMLTop(Print *p) {
  unsigned long sec = CONFIG_getUpTime() / 1000;
  p->printf_P(htmlTop,
    configuration.name,
    isApMode() ? softAP_SSID : SSID, isApMode() ? 100 : dBmtoPercentage(WiFi.RSSI()),
    mqttStatusHtml().c_str(),
    (int)(sec / 3600), (int)((sec / 60) % 60), (int)(sec % 60),
    configuration.name
  );
}

void CWifiManager::printHTMLBottom(Print *p) {
  p->printf_P(htmlBottom, VERSION);
}

// Applies a configuration import (POST /config). Works on a copy and commits only if the whole request is valid.
bool CWifiManager::updateConfigFromJson(JsonDocument jsonObj, String *error) {

  configuration_t c = configuration;

  if (!jsonObj["name"].isNull()) {
    const char *name = jsonObj["name"] | "";
    if (!strlen(name)) {
      if (error) *error = "name can't be blank";
      return false;
    }
    strlcpy(c.name, name, sizeof(c.name));
  }

  #ifdef WIFI
  if (!jsonObj["wifiSsid"].isNull()) {
    strlcpy(c.wifiSsid, jsonObj["wifiSsid"] | "", sizeof(c.wifiSsid));
  }
  if (!jsonObj["wifiPassword"].isNull()) {
    const char *password = jsonObj["wifiPassword"] | "";
    if (strlen(password) >= sizeof(c.wifiPassword)) {
      if (error) *error = "wifiPassword is longer than 62 characters";
      return false;
    }
    strlcpy(c.wifiPassword, password, sizeof(c.wifiPassword));
  }
  if (!jsonObj["wifiPower"].isNull()) {
    c.wifiPower = jsonObj["wifiPower"].as<int8_t>();
  }
  if (!jsonObj["ntpServer"].isNull()) {
    strlcpy(c.ntpServer, jsonObj["ntpServer"] | "", sizeof(c.ntpServer));
  }
  if (!jsonObj["gmtOffset_sec"].isNull()) {
    long offset = jsonObj["gmtOffset_sec"].as<long>();
    if (offset < -12 * 3600 || offset > 14 * 3600) {
      if (error) *error = "gmtOffset_sec out of range";
      return false;
    }
    c.gmtOffset_sec = offset;
  }
  if (!jsonObj["daylightOffset_sec"].isNull()) {
    c.daylightOffset_sec = jsonObj["daylightOffset_sec"].as<int>();
  }
  #endif

  #ifdef SCREEN
  if (!jsonObj["screenBrightness"].isNull()) {
    int b = jsonObj["screenBrightness"].as<int>();
    if (b < SCREEN_MIN_BRIGHTNESS || b > 100) {
      if (error) *error = "screenBrightness must be " + String(SCREEN_MIN_BRIGHTNESS) + " to 100";
      return false;
    }
    c.screenBrightness = b;
  }
  if (!jsonObj["screenSaverSec"].isNull()) {
    long sec = jsonObj["screenSaverSec"].as<long>();
    if (!CONFIG_isValidScreenSaver(sec)) {
      if (error) *error = "screenSaverSec must be 0 (off) or " + String(SCREEN_SAVER_MIN_SEC) + " to " + String(SCREEN_SAVER_MAX_SEC);
      return false;
    }
    c.screenSaverSec = sec;
  }
  #endif

  #ifdef DEEP_SLEEP
  if (!jsonObj["deepSleepDurationSec"].isNull()) {
    long sec = jsonObj["deepSleepDurationSec"].as<long>();
    if (!CONFIG_isValidSleep(sec)) {
      if (error) *error = "deepSleepDurationSec must be 0 (off) or " + String(SLEEP_MIN_SEC) + " to " + String(SLEEP_MAX_SEC);
      return false;
    }
    c.deepSleepDurationSec = sec;
  }
  #endif

  if (!jsonObj["buzzerVolume"].isNull()) {
    int v = jsonObj["buzzerVolume"].as<int>();
    if (v < 0 || v > 100) {
      if (error) *error = "buzzerVolume must be 0 to 100";
      return false;
    }
    c.buzzerVolume = v;
  }

  // Sensors are detected: "sensorType" and "ina219Address" from older exports are ignored
  static const struct { const char *key; uint16_t configuration_t::*field; } shunts[] = {
    { "ina219ShuntMilliOhm", &configuration_t::ina219ShuntMilliOhm },
    { "ina3221ShuntMilliOhm", &configuration_t::ina3221ShuntMilliOhm },
  };
  for (auto &shunt : shunts) {
    if (jsonObj[shunt.key].isNull()) continue;
    long mohm = jsonObj[shunt.key].as<long>();
    if (mohm < 1 || mohm > INA_MAX_SHUNT_MOHM) {
      if (error) *error = String(shunt.key) + " must be 1 to " + String(INA_MAX_SHUNT_MOHM);
      return false;
    }
    c.*shunt.field = mohm;
  }

  #ifdef MQTT
  if (!jsonObj["mqttServer"].isNull()) {
    String server = jsonObj["mqttServer"] | "";
    server.trim();
    strlcpy(c.mqttServer, server.c_str(), sizeof(c.mqttServer));
  }
  if (!jsonObj["mqttPort"].isNull()) {
    long port = jsonObj["mqttPort"].as<long>();
    if (port < 1 || port > 65535) {
      if (error) *error = "mqttPort must be 1 to 65535";
      return false;
    }
    c.mqttPort = port;
  }
  if (!jsonObj["mqttUser"].isNull()) {
    strlcpy(c.mqttUser, jsonObj["mqttUser"] | "", sizeof(c.mqttUser));
  }
  if (!jsonObj["mqttPassword"].isNull()) {
    strlcpy(c.mqttPassword, jsonObj["mqttPassword"] | "", sizeof(c.mqttPassword));
  }
  if (!jsonObj["mqttTopic"].isNull()) {
    setMqttBaseTopic(c.mqttTopic, sizeof(c.mqttTopic), jsonObj["mqttTopic"] | "");
  }
  if (!jsonObj["mqttDiscovery"].isNull()) {
    c.mqttDiscovery = jsonObj["mqttDiscovery"].as<bool>();
  }
  if (!jsonObj["mqttIntervalSec"].isNull()) {
    long interval = jsonObj["mqttIntervalSec"].as<long>();
    if (interval < 1 || interval > MQTT_MAX_INTERVAL_SEC) {
      if (error) *error = "mqttIntervalSec must be 1 to " + String(MQTT_MAX_INTERVAL_SEC);
      return false;
    }
    c.mqttIntervalSec = interval;
  }
  #endif

  configuration = c;
  return true;
}

String CWifiManager::mqttStatusHtml() {
  #ifdef MQTT
  if (!mqtt.isEnabled() || isApMode()) {
    return "";
  }
  if (mqtt.isConnected()) {
    return "<span>MQTT ✅ ▪ </span>";
  }
  return String("<span>MQTT <a href='mqtt' title='") + CMqttManager::stateText(mqtt.getStateCode())
    + "'>❌<sup>" + mqtt.getStateCode() + "</sup></a> ▪ </span>";
  #else
  return "";
  #endif
}

#ifdef MQTT

// Base topic without wildcards or surrounding slashes, MQTT_TOPIC if nothing is left
static void setMqttBaseTopic(char *dst, size_t size, String topic) {
  topic.trim();
  topic.replace("#", "");
  topic.replace("+", "");
  topic.replace(" ", "_");
  while (topic.startsWith("/")) topic.remove(0, 1);
  while (topic.endsWith("/")) topic.remove(topic.length() - 1);
  if (!topic.length()) topic = MQTT_TOPIC;
  strlcpy(dst, topic.c_str(), size);
}

// Saved and applied without a reboot: the MQTT task reconnects with the new settings
void CWifiManager::handleMqtt(AsyncWebServerRequest *request) {
  Log.traceln("handleMqtt: %s", request->methodToString());

  if (request->method() == HTTP_POST) {
    long port = request->arg("mqttPort").toInt();
    long interval = request->arg("mqttIntervalSec").toInt();
    if (port < 1 || port > 65535 || interval < 1 || interval > MQTT_MAX_INTERVAL_SEC) {
      AsyncResponseStream *response = request->beginResponseStream("text/plain; charset=UTF-8", 128);
      response->setCode(400);
      response->printf("port must be 1 to 65535 and the interval 1 to %d seconds", MQTT_MAX_INTERVAL_SEC);
      request->send(response);
      return;
    }

    String server = request->arg("mqttServer");
    server.trim();
    strlcpy(configuration.mqttServer, server.c_str(), sizeof(configuration.mqttServer));
    configuration.mqttPort = port;
    String user = request->arg("mqttUser");
    user.trim();
    strlcpy(configuration.mqttUser, user.c_str(), sizeof(configuration.mqttUser));
    if (!user.length()) {
      strcpy(configuration.mqttPassword, "");
    } else if (request->arg("mqttPassword").length()) {
      // Blank keeps the saved password, which is never sent back to the page
      strlcpy(configuration.mqttPassword, request->arg("mqttPassword").c_str(), sizeof(configuration.mqttPassword));
    }
    setMqttBaseTopic(configuration.mqttTopic, sizeof(configuration.mqttTopic), request->arg("mqttTopic"));
    configuration.mqttDiscovery = request->hasArg("mqttDiscovery");
    configuration.mqttIntervalSec = interval;
    Log.infoln("MQTT server '%s:%u', topic '%s', discovery %d, every %u s", configuration.mqttServer,
      configuration.mqttPort, configuration.mqttTopic, configuration.mqttDiscovery, configuration.mqttIntervalSec);

    EEPROM_saveConfig();
    mqtt.reconfigure();

    AsyncResponseStream *response = request->beginResponseStream("text/plain; charset=UTF-8", 64);
    response->print("OK");
    request->send(response);
    return;
  }

  String state;
  if (!mqtt.isEnabled()) {
    state = "off (no server set)";
  } else if (isApMode()) {
    state = "waiting for the WiFi network";
  } else {
    state = CMqttManager::stateText(mqtt.getStateCode());
  }
  String base = CMqttManager::baseTopic();
  String node = String(DEVICE_NAME) + "_" + CONFIG_getDeviceId();

  AsyncResponseStream *response = request->beginResponseStream("text/html; charset=UTF-8", 8192);
  printHTMLTop(response);
  response->printf_P(htmlMqtt,
    mqtt.isConnected() ? "✅" : (mqtt.isEnabled() ? "❌" : "⏸️"), state.c_str(),
    configuration.mqttServer, (unsigned)configuration.mqttPort, configuration.mqttUser,
    strlen(configuration.mqttPassword) ? "saved - leave blank to keep" : "none",
    configuration.mqttTopic, configuration.mqttDiscovery ? "checked" : "",
    (unsigned)configuration.mqttIntervalSec, MQTT_MAX_INTERVAL_SEC,
    base.c_str(), base.c_str(), base.c_str(), base.c_str(), base.c_str(),
    MQTT_DISCOVERY_PREFIX, node.c_str());
  printHTMLBottom(response);
  request->send(response);
}

// Configuration JSON on <base>/config, from the MQTT task: same as POST /config, but rebooting only
// for WiFi changes; the rest applies live
void CWifiManager::applyConfigFromMqtt(JsonDocument &json) {
  configuration_t before = configuration;
  String error;
  if (!updateConfigFromJson(json, &error)) {
    Log.errorln("Rejected configuration from MQTT: %s", error.c_str());
    return;
  }
  EEPROM_saveConfig();
  Log.noticeln("Applied configuration from MQTT");

  if (strcmp(before.wifiSsid, configuration.wifiSsid) || strcmp(before.wifiPassword, configuration.wifiPassword)
      || before.wifiPower != configuration.wifiPower) {
    Log.noticeln("WiFi settings changed, rebooting");
    tMillis = millis();
    rebootNeeded = true;
    return;
  }
  if (strcmp(before.mqttServer, configuration.mqttServer) || before.mqttPort != configuration.mqttPort
      || strcmp(before.mqttUser, configuration.mqttUser) || strcmp(before.mqttPassword, configuration.mqttPassword)
      || strcmp(before.mqttTopic, configuration.mqttTopic) || before.mqttDiscovery != configuration.mqttDiscovery) {
    mqtt.reconfigure();
  }
  if (before.gmtOffset_sec != configuration.gmtOffset_sec || strcmp(before.ntpServer, configuration.ntpServer)) {
    CONFIG_applyTimezone();
  }
  device->configChanged();
}

#endif
