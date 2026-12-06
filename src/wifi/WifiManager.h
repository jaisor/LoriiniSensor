#pragma once

#include "wifi/WiFiCompat.h"
#include <DNSServer.h>
#include <ESPAsyncWebServer.h>
#include <ArduinoJson.h>
#include <Print.h>
#include <atomic>
#ifndef ESP8266
  #include <mutex>
#endif

#include "Configuration.h"
#include "Device.h"
#ifdef MQTT
  #include "wifi/MqttManager.h"
#endif

int dBmtoPercentage(int dBm);   // 0-100 from RSSI

#define WIFI_SCAN_MAX 20   // Networks listed on the WiFi page

typedef enum {
  WF_CONNECTING = 0,
  WF_LISTENING = 1
} wifi_status;

// Joins the configured network, or runs a soft AP (<DEVICE_NAME>_<chip id>) when there is none or it
// can't be reached, and serves the configuration web UI, JSON API and OTA updates on either. As a soft
// AP it is also a captive portal: every name resolves to it and unknown pages lead to the WiFi page,
// so phones open it by themselves. Owns the MQTT client (CMqttManager, its own task), which publishes
// while joined to a network. With DEEP_SLEEP it decides when the device may sleep (isSleepDue()).
class CWifiManager {

private:
  bool rebootNeeded;
  uint8_t wifiRetries;
  unsigned long tMillis;
  unsigned long tsRssi;
  wifi_status status;
  char softAP_SSID[32];
  char SSID[32];
  unsigned long tsAPReboot;
  // Authentication failed at the configured transmit power: joining at WIFI_STEP_DOWN_POWER (for this boot,
  // and saved once that works)
  bool txPowerStepDown = false;
  std::atomic<uint8_t> disconnectReason{0};   // Last station disconnect reason since connect() (WiFi event task)
  #ifdef ESP8266
  WiFiEventHandler staDisconnectedHandler;    // Keeps the handler registered
  #endif

  // Networks nearby, for the WiFi page: /wifi/scan (web task) asks, loop() scans
  struct wifi_network_t {
    char ssid[33];
    int8_t rssi;
    bool open;
  };
  wifi_network_t scanResults[WIFI_SCAN_MAX];   // Strongest first, one per SSID
  uint8_t scanCount = 0;
  unsigned long tsScan = 0;                    // When the results were taken, 0 = never
  unsigned long tsScanStart = 0;
  std::atomic<bool> scanRequested{false};
  std::atomic<bool> scanRunning{false};
  #ifdef ESP8266
  // A single thread: the web server's callbacks run between loop() calls, never during one
  struct no_lock_t { void lock() {} void unlock() {} };
  no_lock_t scanLock;
  #else
  std::mutex scanLock;                         // scanResults, scanCount, tsScan
  #endif
  void scanLoop();
  void handleWifiScan(AsyncWebServerRequest *request);

  AsyncWebServer* server;
  bool serverStarted = false;  // Routes are registered once; the server stays up across WiFi drops
  DNSServer *dns = nullptr;    // Captive portal, while running the soft AP
  std::atomic<unsigned long> tsWebActivity{0};   // Last web request (web server task)
  std::atomic<bool> otaActive{false};
  #if defined(DEEP_SLEEP) && defined(SENSORS)
  bool noSensorsHold = false;   // Kept awake for want of sensors, logged once
  #endif

  JsonDocument deviceJson;

  CDevice *device;

  #ifdef MQTT
  CMqttManager mqtt;
  void handleMqtt(AsyncWebServerRequest *request);
  void applyConfigFromMqtt(JsonDocument &json);
  #endif
  String mqttStatusHtml();   // For the page header, "" when MQTT is off

  String currentIP();
  void connect();
  void listen();
  void startServer();

  void handleRoot(AsyncWebServerRequest *request);
  void handleWifi(AsyncWebServerRequest *request);
  void handleDevice(AsyncWebServerRequest *request);
  void handleFactoryReset(AsyncWebServerRequest *request);
  void handleReboot(AsyncWebServerRequest *request);
  // A PROGMEM file as is; cacheable for a day (the dashboard's are linked with ?v=<version>)
  static void sendAsset(AsyncWebServerRequest *request, const char *type, const char *data);

  void handleRestAPI_Status(AsyncWebServerRequest *request);
  void handleRestAPI_Config(AsyncWebServerRequest *request);
  void handleRestAPI_History(AsyncWebServerRequest *request);   // /api/history?id=<sensor id>
  void fillStatusJson(JsonDocument &json);

  void printHTMLTop(Print *p);
  void printHTMLBottom(Print *p);

  bool isApMode();
  bool sleepEnabled();   // Set to sleep, and able to: there is something to report to
  int8_t txPower();   // In 0.25 dBm steps: the configured power, or the step-down one
  void applyTxPower();

  bool updateConfigFromJson(JsonDocument jsonObj, String *error = nullptr);

public:
  explicit CWifiManager(CDevice *device);
  void loop();

  bool isRebootNeeded() const { return rebootNeeded; }

  #ifdef DEEP_SLEEP
  // Time to sleep: reported over MQTT (or given up on that), nobody on the web pages, not in setup mode,
  // and a sensor found
  bool isSleepDue();
  void prepareSleep();   // Disconnects MQTT (without "offline") and switches WiFi off
  #endif
};
