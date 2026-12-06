#pragma once

// WiFi and async TCP headers of the platform. The two cores mostly share the WiFi API; the rest is
// handled where it's used (#ifdef ESP8266).
#ifdef ESP8266
  #include <ESP8266WiFi.h>
  #include <ESPAsyncTCP.h>
#else
  #include <WiFi.h>
  #include <AsyncTCP.h>
#endif
