# Loriini Sensor

<p align="center">
  <img src="docs/img/rainbow-lorikeet.jpg" alt="Rainbow lorikeet, one of the Loriini" width="320"><br>
  <sub>A rainbow lorikeet, one of the Loriini (lories and lorikeets) the project is named after.
  Photo: ClickerHappy, via <a href="https://lafeber.com/pet-birds/">Lafeber</a>.</sub>
</p>

ESP32 firmware (PlatformIO + Arduino) for the Waveshare [ESP32-S3-Touch-LCD-1.69](https://docs.waveshare.com/ESP32-S3-Touch-LCD-1.69),
[ESP32-S3-Touch-AMOLED-1.8](https://docs.waveshare.com/ESP32-S3-Touch-AMOLED-1.8) and
[ESP32-C5-Touch-AMOLED-1.8](https://docs.waveshare.net/ESP32-C5-Touch-AMOLED-1.8):
WiFi with a setup access point, a web UI for configuration, OTA updates, and a state-driven UI on the screen
showing the I2C sensors it finds: current / voltage monitors and environment sensors, several at once. The
readings are also published over MQTT, with Home Assistant discovery.

The same firmware also builds **headless**, for plain ESP32, ESP32-C3, ESP32-S3, Seeed XIAO and ESP8266 boards
without a screen: set up and read through the web UI, MQTT and the JSON API, with optional deep sleep between
readings for battery power (see [Headless boards](#headless-boards)).

It is a gadget on [Loriini Base](https://github.com/jaisor/LoriiniBase), which runs the board (power, buttons,
touch, buzzer, battery, the LCD and its page carousel), WiFi and the setup access point, the web UI and JSON API,
settings, MQTT, OTA and deep sleep. This repository holds what is specific to the sensors: their drivers and
detection, their pages on the screen, the web dashboard, and their MQTT topics and Home Assistant entities.

## Build and flash

PlatformIO downloads Loriini Base at the release [platformio.ini](platformio.ini) names
(`https://github.com/jaisor/LoriiniBase.git#v1.1.0` in `lib_deps`):

```bash
git clone https://github.com/jaisor/LoriiniSensor.git
cd LoriiniSensor
pio run                      # build (env waveshare_s3_lcd169)
pio run -t upload            # flash over USB
pio device monitor           # serial log over the native USB port
```

For the 1.8" AMOLED boards use their environments (`pio run -e waveshare_c5_amoled18 -t upload`):

| Environment | Board | SDA | SCL |
|---|---|---|---|
| `waveshare_s3_amoled18` | ESP32-S3-Touch-AMOLED-1.8, V1 (SH8601 panel, FT3168 touch) and V2 (CO5300, CST820) | 15 | 14 |
| `waveshare_c5_amoled18` | ESP32-C5-Touch-AMOLED-1.8 | 8 | 9 |

They work like the LCD board, with these differences (Loriini Base README, AMOLED boards): the same screens, scaled
up to the 368x448 AMOLED; button sounds play on the speaker instead of a buzzer; PWR switches them on without a
latch, and holding it switches the board off through its power management chip. Connect sensors to the SDA and SCL
pads and 3.3V. An AHT10 / AHT20 can't be used on an S3 V1 board: its touch chip has the same address, 0x38.

To work on the base at the same time, clone it next to this repository and replace that line with
`symlink://../LoriiniBase`: PlatformIO then builds the local copy, uncommitted changes included. Put the release
tag back before committing (after releasing the base), since the GitHub Actions build uses what `lib_deps` names.

**Updating from a version before Loriini Base.** The settings move from the old EEPROM layout to the base's
settings store. They are imported on the first boot of the new firmware (WiFi, name, time zone, screen, sound,
shunt resistors, MQTT and deep sleep), so the device rejoins its network and keeps its MQTT topics and Home
Assistant entities. The old copy is then invalidated, so a later factory reset doesn't bring it back.

If the board doesn't show up as a serial port, hold **BOOT**, press **RST**, release BOOT, and upload again.

## Headless boards

Boards without the Waveshare screen build from the environments below (`pio run -e xiao_esp32c3 -t upload`, ...).
They have no screen, buttons or buzzer: everything is done on the web UI, and the readings go out over MQTT and
`/api`. Sensors go on the board's default I2C pins (VCC 3.3V, GND):

| Environment | Board | SDA | SCL |
|---|---|---|---|
| `esp32` | ESP32 DevKit (ESP-WROOM-32), 4MB | GPIO 21 | GPIO 22 |
| `esp32c3` | ESP32-C3 DevKitM-1 and other C3 boards with a USB-UART bridge chip, 4MB | GPIO 7 | GPIO 6 |
| `esp32c3_usb` | ESP32-C3 SuperMini and other C3 boards whose USB port is the chip's own, 4MB | GPIO 7 | GPIO 6 |
| `esp32s3` | ESP32-S3 DevKitC-1 and similar, 4MB or more | GPIO 8 | GPIO 9 |
| `xiao_esp32c3` | Seeed XIAO ESP32C3 | D4 (GPIO 6) | D5 (GPIO 7) |
| `xiao_esp32s3` | Seeed XIAO ESP32S3 (and Sense) | D4 (GPIO 5) | D5 (GPIO 6) |
| `xiao_esp32c6` | Seeed XIAO ESP32C6 | D4 (GPIO 22) | D5 (GPIO 23) |
| `xiao_esp32c5` | Seeed XIAO ESP32C5 | D4 | D5 |
| `esp8266` | ESP-12E / ESP-12F boards: NodeMCU, Wemos D1 mini | D2 (GPIO 4) | D1 (GPIO 5) |

A C3 board without a bridge chip built as `esp32c3` runs, but its log doesn't come out on USB: use
`esp32c3_usb`.

Other pins: add `-D I2C_SDA=<gpio> -D I2C_SCL=<gpio>` to the environment's `build_flags` (the defaults are in
Loriini Base's `src/loriini/Board.h`). Another board of the
same chip family usually works with its own `board =` in a copy of the closest environment.

**Setup.** As on the Waveshare board, with no network configured the device starts the access point
`LoriiniSensor_<chip id>` (password `password123`). The access point is also a captive portal: a phone or laptop
joining it is offered the WiFi page by itself (otherwise open <http://192.168.4.1>). Once on your network, find the
device's address in your router, or set up MQTT and read `ip` from `<base>/json`.

**ESP8266.** The web pages are kept in flash and the log buffer is smaller (2KB), but RAM is still tight (about
35KB free once running). MQTT runs from the main loop, as the ESP8266 has no tasks, so connection attempts to a
broker that can't be reached hold up the loop for a few seconds.

### Deep sleep

For battery-powered sensors, **Deep sleep** on the Device page (also `deepSleepDurationSec` in the backup file,
`/config` and the MQTT `config` topic; 0 or 10 to 3600 seconds) makes the device report and sleep in a cycle, like
[wifi-climate-sensor](https://github.com/jaisor/wifi-climate-sensor):

1. Wake (a fresh boot), join the network, find the sensors and take readings.
2. Connect to MQTT and publish the diagnostics and every sensor that answers, then wait 2 seconds for a retained
   message on `<base>/config` (which can change the settings, including turning sleep off).
3. Power the sensors down (INA219 / INA3221 power-down mode, BME280 sleep mode) and deep sleep for the set time,
   waking on a timer.

It needs an MQTT server: without one the device has nothing to report to and stays awake. It doesn't sleep:

- for a minute after power on or a reset (not after a wake), so the web page can be reached;
- for two minutes after any web request: the status page, which refreshes every second, keeps it awake while open;
- while in setup mode (the access point) with someone connected, or no network configured;
- while no sensors are found: it keeps looking for one (every 5 seconds) and sleeps once one is found and reported;
- during an OTA update.

If the network or the broker can't be reached within a minute it sleeps anyway and tries again at the next wake.
To turn sleep off without catching the device awake, publish `{"deepSleepDurationSec":0}` retained to
`<base>/config`, or factory reset it.

While it sleeps the device stays `online` on MQTT: it disconnects cleanly, so the broker doesn't send the last will.
Discovery instead gives every entity an `expire_after` of two sleep periods plus a minute, so Home Assistant shows
the values as unavailable once the device misses two wakes. Waking from deep sleep doesn't count towards the factory
reset (and doesn't write to flash); power-cycling still does.

**ESP8266:** the timer wakes the chip through its reset pin: wire GPIO16 (D0) to RST, or it never wakes.
On many cheap modules it resets but then hangs, because the flash chip doesn't come back from its power-down: **Keep
the flash chip on in deep sleep** (Device page, on by default) avoids that. If one still hangs, see Loriini Base's
README, Headless boards, for the resistor that has fixed it for many.

## First boot

With no network configured the device starts an access point and shows it on screen:

- SSID `LoriiniSensor_<chip id>`, password `password123`
- open <http://192.168.4.1>, go to ⚙️ → **WiFi** and enter your network

After it joins your network the screen shows the IP address of the web UI. If it can't join the network within
a minute it falls back to the access point, and from there retries the network every minute while nobody is
connected.

If joining fails authentication (`AUTH_FAIL` in the log) at more than 8.5 dBm, the device retries at 8.5 dBm and,
if that works, keeps it as its transmit power (the WiFi page shows it). Many ESP32-C3 boards, the C3 SuperMini
especially, can't complete the handshake at full power. If it fails at 8.5 dBm too, check the password (the log
gives its length; up to 63 characters) and that the network allows WPA2 on 2.4 GHz: WPA/TKIP-only and WPA3-only
networks are refused.

## Web UI

| Route | |
|---|---|
| `/` | Sensor dashboard (below), then status: network, time, deep sleep, battery, memory |
| `/wifi` | Network and transmit power (saves and reboots); lists the networks nearby to pick from |
| `/wifi/scan` | Networks nearby as JSON (`?refresh` scans again) |
| `/device` | Name, timezone, screen brightness, screen saver, button sounds volume (Waveshare) or deep sleep (headless), detected sensors and shunt resistors (applied live), config export/import, reboot, factory reset |
| `/mqtt` | MQTT broker, base topic, Home Assistant discovery and publish interval (applied live), connection status, topic list |
| `/update` | OTA firmware update (ElegantOTA) |
| `/api` | Status JSON, including a `sensors` array with each sensor's `id` and readings |
| `/api/history?id=` | The graph history the device keeps for a sensor: 10 min of environment values (6 s apart), 20 s of current per power channel (200 ms apart), oldest first |
| `/config` | `GET` settings JSON (no WiFi password), `POST` JSON to import (saves and reboots) |
| `/log` | Recent log lines (reading clears them) |

In setup mode (access point) any other address redirects to `/wifi` (captive portal).

The status page opens with a dashboard: a card per detected sensor, with a row per value (temperature, humidity, ...) or, for the current monitors, per channel (current, voltage and power). Each value is shown large with a graph of the last 10 minutes to its right; hovering over or touching a graph shows the value at that time, and the caption gives the range. The graphs start with the history the device keeps (`/api/history`) and grow from the page's polls of `/api` every second, so voltage and power graphs fill while the page is open. Cards collapse with a click on their title, and the browser remembers that.

## OTA updates (ElegantOTA Pro)

The `/update` page uses [ElegantOTA Pro](https://elegantota.pro), the paid version of ElegantOTA. PlatformIO
fetches it from a private Git repository (`softt-io/ElegantOTA-Pro`), so the build fails at dependency install
without access to it. To build with the free [ElegantOTA](https://github.com/ayushsharma82/ElegantOTA) instead:

1. In [platformio.ini](platformio.ini), under `lib_deps`, comment out the Pro line and uncomment the free one:

   ```ini
   ; https://github.com/softt-io/ElegantOTA-Pro.git
   ayushsharma82/ElegantOTA@^3.1.7
   ```

Loriini Base uses whichever of the two is listed (with neither, the firmware builds without `/update`).

The GitHub Actions build ([.github/workflows/main.yml](.github/workflows/main.yml)) clones a private fork of
the Pro repository (`jaisor/ElegantOTA-Pro`) with that fork's read-only deploy key, from the repository secret
`ELEGANTOTA_PRO_DEPLOY_KEY` (Loriini Base's README, OTA updates, has why and how). It builds what the fork has:
`gh repo sync jaisor/ElegantOTA-Pro` brings in new versions. Builds without the secret, including pull requests from
forks, fail at that step.

The firmware only uses the API both versions share (`begin`, `onStart`, `onEnd`, `loop`), and
`ELEGANTOTA_USE_ASYNC_WEBSERVER=1` in `build_flags` applies to both, so nothing else needs to change.

## Sensors

Sensors go on the board's I2C bus (also on the extension header; headless boards: see the table
[above](#headless-boards)) and are found automatically: at boot, and every
5 seconds after, so they can be plugged in while it runs. Each one gets its own page in the carousel, and any
mix of them can be connected at once as long as their addresses differ (up to 8).

| I2C pin | Board |
|---|---|
| VCC | 3.3V |
| GND | GND |
| SDA | GPIO 11 |
| SCL | GPIO 10 |

| Sensor | Measures | Addresses | Updates |
|---|---|---|---|
| INA219 | Bus voltage, current, power | 0x40-0x4F | 5x a second |
| INA3221 | The same on 3 channels | 0x40-0x43 | 5x a second |
| BME280 | Temperature, humidity, pressure | 0x76, 0x77 | every second |
| BMP280 | Temperature, pressure | 0x76, 0x77 | every second |
| BME680, BME688 | Temperature, humidity, pressure, gas resistance | 0x76, 0x77 | every 3 seconds |
| AHT10 | Temperature, humidity | 0x38, 0x39 | every 2 seconds |
| AHT20 (AHT21, AHT25) | Temperature, humidity | 0x38 | every 2 seconds |

The environment sensors update as often as their datasheets allow without self-heating skewing the temperature:
the AHTs ask for 2 seconds or more between measurements, and the BME68x heats its gas sensor to 320C for each
reading. Its gas value is the raw resistance of that sensor (higher means cleaner air); it drifts for the first
minutes after power-up and differs between chips, so compare it with itself over time. An air quality index
would need Bosch's closed-source BSEC library, which isn't used.

**Power monitors.** Put VIN+ / VIN- (INA3221: each channel's IN+ / IN-) in series with the load's supply (high
side). The voltage is measured on the load side. Current comes from the shunt resistor value set on the Device web
page, one for all INA219s and one for all INA3221 channels; both default to 100 milliohm, as on the common boards.
With 0.1 ohm the INA219 reads +-3.2A at 0.1mA resolution with up to 26V bus voltage, and the INA3221 +-1.6A at
0.4mA. Each INA219 or INA3221 needs its own address, set with its A0/A1 straps.

**Nothing connected.** With its wires off, a monitor's inputs float and the current reading swings by amps of
noise, while the voltage reads about 0 V. So a channel counts as connected only once its voltage reaches 0.5 V
(and as disconnected again below 0.3 V): until then it shows "Not connected", its current and power are 0
(also in `/api` and MQTT, with `"connected": false`), and the noise stays out of the averages and the graph.
That also covers unused INA3221 channels. It assumes high-side wiring, as above: with the shunt in the ground
return (low side) VIN- sits near 0 V and the channel would never count as connected. A 100 kOhm resistor from
VIN- to GND keeps disconnected inputs at 0 V in hardware as well; it adds V / 100 kOhm to the measured current
(0.12 mA at 12 V, about one step of the INA219's resolution).

**Detection.** Only the addresses above are probed. The INA3221 and the Bosch chips are identified by their ID
registers before anything is written to them. At 0x38-0x39 the device is soft-reset and taken as an AHT if it then
reports itself calibrated; the AHT10 and AHT20 are told apart by the CRC byte only the AHT20 sends. Other TI and Bosch chips at these addresses are left alone. The INA219
has no ID register, so any other device at 0x40-0x4F gets the INA219 reset and configuration written to it to see
whether it takes them: keep chips such as a PCA9685 or Si7021 (both at 0x40) off this bus. A device that isn't
recognized is not tried again until it leaves the bus. A sensor that stops answering shows "Not responding" and is
retried every 5 seconds; after a minute its page is dropped.

## MQTT and Home Assistant

Set a broker on the **MQTT** web page (⚙️ → MQTT); MQTT stays off while the server is blank. Changes apply
without a reboot. The device then publishes every sensor it finds, under `<base>` = `<base topic>/<device id>`
(base topic `loriini_sensor` by default):

| Topic | |
|---|---|
| `<base>/availability` | `online`, or `offline` (last will), retained |
| `<base>/<sensor>/state` | The sensor's values, retained: the same JSON as its entry in `/api` |
| `<base>/<sensor>/availability` | `online` / `offline` as the sensor answers, retained |
| `<base>/json` | Device: IP, signal, battery, memory, every minute, retained |
| `<base>/config` | Configuration JSON in, the same fields as the backup file; applied live, WiFi changes reboot |

`<sensor>` is the model and I2C address, e.g. `bme280_76` or `ina3221_40`, so a sensor keeps its topics across
reboots. Values are sent every publish interval (10 seconds by default, 1 to 3600), each the average of the
readings since the previous one; a power monitor reading 5 times a second averages 50 readings into each value.
A sensor that stops answering is marked `offline` right away, and one dropped (unplugged for a minute) has its
topics cleared.

**Home Assistant discovery** (on by default) adds the device with an entity per value: voltage, current and
power per channel for the power monitors (`INA3221 0x40 CH1 current`, ...), temperature, humidity, pressure and
gas resistance for the environment sensors, and WiFi signal, IP address and battery as diagnostics. Entities
are unavailable while their sensor doesn't answer. Sensors plugged in later get their entities when they are
found; dropped ones, and ones that are gone at the next connection (20 seconds after it, the time sensors take
to be identified), are removed. Turning discovery off removes them all. Discovery is sent again whenever Home
Assistant restarts (`homeassistant/status`). The topics are
`homeassistant/sensor/LoriiniSensor_<device id>/<entity>/config`.

MQTT runs in its own task, so a broker that can't be reached (connection attempts every 15 seconds, each
blocking for seconds) never stalls the screen or buttons (on the ESP8266, which has no tasks, it runs from the
main loop).

### Grafana dashboard

[docs/grafana-dashboard.json](docs/grafana-dashboard.json) charts the MQTT values in Grafana. It has these rows:

| Row | Panels |
|---|---|
| Environment | Temperature, humidity, pressure and gas resistance: the latest value and a chart, a series per sensor |
| Power | One row per INA219 / INA3221 (the *Power sensor* selector): current, voltage and power, a series per channel. Channels without bus voltage are left out |
| Ranges (last 24h) | Minimum and maximum of each environment value, per sensor |
| Device (collapsed) | WiFi signal, uptime, free heap, sensor count, battery (Waveshare) and publish interval |

The chart legends list the last value and the minimum, maximum and mean over the selected time range. Pick
the device with the *Device* selector at the top, which lists devices by the name set on their Device page.

#### How it fits together

```
device ──MQTT──> broker ──> mqtt-json-prometheus-exporter ──/metrics──> Prometheus ──> Grafana
```

The device publishes JSON to the broker (topics in the table above). The
[mqtt-json-prometheus-exporter](https://github.com/jaisor/mqtt-json-prometheus-exporter) subscribes to those
topics and turns every numeric JSON field into a Prometheus gauge, named from a prefix and the field's path, and
labelled from the topic's `+device` / `+sensor` levels. Prometheus scrapes the exporter, and the dashboard
queries Prometheus.

1. **Device:** set the broker on the MQTT page. Note the base topic (`loriini_sensor` by default).
2. **Exporter:** copy [docs/mqtt-json-prometheus-exporter/config.yaml](docs/mqtt-json-prometheus-exporter/config.yaml)
   into the exporter's configuration folder. Set the broker's address, and change `loriini_sensor` in the
   patterns if your base topic differs. Keep the prefixes and leave `global.prefix` blank: they make the metric
   names the dashboard queries. Then run the exporter, e.g. with Docker:

   ```shell
   docker run -dit --restart unless-stopped --name mqtt-json-prometheus-exporter      -v /etc/mjpe:/config -p 9001:8080      jaisor/mqtt-json-prometheus-exporter:latest
   ```

   The power monitors' values are in a JSON array (`channels`). The exporter needs to be a version that parses
   arrays (with `recursive: Yes`); older versions skip them, and the Power rows stay empty.
3. **Prometheus:** add a scrape job for the exporter:

   ```yaml
     - job_name: 'mqtt_json'
       scrape_interval: 30s
       static_configs:
       - targets: ['server.lan:9001']
   ```

4. **Grafana:** open **Dashboards → New → Import**, upload `docs/grafana-dashboard.json`, then choose the
   Prometheus data source in the *Data source* selector at the top.

The metrics have `device` (device id) and `sensor` (model and I2C address, e.g. `ina3221_42`) labels:

| Metric | From |
|---|---|
| `loriini_sensor_temperature_c`, `_humidity_pct`, `_pressure_hpa`, `_gas_ohm` | Environment sensors |
| `loriini_sensor_channels_<0-2>_voltage_v`, `_current_a`, `_power_w`, `_connected`, `_over_range` | Power sensors, channel 1 is `0`; `connected` and `over_range` are 1 / 0 |
| `loriini_device_wifi_rssi`, `_uptime_millis`, `_heap_free`, `_sensor_count`, `_battery_v`, ... | `<base>/json`, with a `name` label |
| `loriini_device_availability`, `loriini_sensor_availability` | `online` = 1, `offline` = 0 |

Notes:

- **Values never expire in the exporter.** A device in deep sleep leaves no gaps in the charts. A dropped sensor
  keeps its last value, though, and so does a renamed device under its old name, until the exporter restarts.
  When it restarts, it gets the retained messages from the broker again.
- **Empty messages:** the device clears a dropped sensor's topics with empty messages. The exporter logs a JSON
  error for each and carries on.
- **Missing values:** a sensor shows only in the panels for values it measures. With no BME680 / BME688
  there is no gas resistance, and the gas panels show no data.

#### Alternative: Telegraf

Telegraf's `mqtt_consumer` with its `prometheus_client` output produces the same metric names. Add this to
its configuration, with the broker's address and credentials and your base topic:

```toml
# Sensor values: <base topic>/<device id>/<sensor>/state
[[inputs.mqtt_consumer]]
  servers = ["tcp://localhost:1883"]
  topics = ["loriini_sensor/+/+/state"]
  name_override = "loriini_sensor"
  data_format = "json"
  ## The JSON parser drops booleans unless they are named here; Prometheus gets them as 1 / 0
  json_string_fields = ["channels_*_connected", "channels_*_over_range"]
  [[inputs.mqtt_consumer.topic_parsing]]
    topic = "loriini_sensor/+/+/state"
    tags = "_/device/sensor/_"

# Device diagnostics: <base topic>/<device id>/json
[[inputs.mqtt_consumer]]
  servers = ["tcp://localhost:1883"]
  topics = ["loriini_sensor/+/json"]
  name_override = "loriini_device"
  data_format = "json"
  tag_keys = ["name"]
  [[inputs.mqtt_consumer.topic_parsing]]
    topic = "loriini_sensor/+/json"
    tags = "_/device/_"
```

Unlike the exporter, `prometheus_client` stops exporting a metric that hasn't been updated for
`expiration_interval` (60 s in its sample configuration). Keep that longer than the publish interval, and with
deep sleep longer than the sleep duration, or the charts have gaps between reports. The charts join points up
to an hour apart.

## Factory reset

Power-cycle the board 3 times, each within 2 seconds of booting, or use **Factory reset** on the Device page.

## On-device UI

A status bar (WiFi, time, battery) sits above a carousel of pages. There are no on-screen titles or button labels;
the controls are the same everywhere, and the **Help** page on the device describes them:

| | Browsing pages | Inside a page | Editing a value |
|---|---|---|---|
| **PWR** click | next page | next item | increase |
| **BOOT** click | previous page | previous item | decrease |
| **PWR** double click | | one level up (closes the page at the top) | back, without saving |
| **PWR** hold | home | home | home, without saving |
| **BOOT** hold | open the page | select | save |
| **BOOT** double click | | cancel, one level up | cancel: the old value comes back |
| Swipe left / right | next / previous page | | |
| Double tap | open the page | | |
| Tap **<** / **>** | | | decrease / increase |
| Long press on the screen | | back to the pages | back to the pages, without saving |

Home is the first sensor page, or the "Sensors" page (where to connect one) while none is connected. Values (brightness, screen saver,
sound) apply as they change, so you see or hear them, but only a BOOT hold keeps them; going up, home or
cancelling puts the old value back.

- **One page per sensor**, sorted by I2C address. Power monitors: current, voltage and power, with a graph of the
  last 20 seconds of current once opened; on an INA3221 the card shows all three channels and PWR / BOOT step
  through them. Environment sensors: temperature, then humidity, pressure and gas resistance as the sensor has them; opened,
  one value at a time with its minimum, maximum and a graph of the last 10 minutes, PWR / BOOT stepping through
  the values.
  With no sensors connected a "Sensors" page shows where to connect one.
- **Settings** - WiFi (details; a BOOT hold forgets the network and restarts in setup mode), screen brightness,
  screen saver, button sounds volume, About. The values have on-screen **<** and **>** buttons to tap besides the
  PWR / BOOT clicks. The sensors' pages show whether each one answers; the Device web page lists them too.
- **Help** - buttons and gestures, sensors, sensors on the web, Settings, screen saver, power, web setup

In setup mode the screen shows how to join the device's WiFi; hold **BOOT** or **PWR**, or double tap, to go to the
pages instead.

## Screen saver

Without a button press or touch for the screen saver time, the screen goes dark (backlight off, panel asleep);
halfway there it dims to half its brightness. Any button or touch brings the brightness back. While dimmed the
input works as usual; when the screen is dark, the press or touch only wakes it, and its click, swipe or tap
is ignored. Set the time under Settings › Screen saver or on the Device web page: off, 15 or 30 seconds, 1, 2, 5
(the default), 10, 15 or 30 minutes, or an hour (a configuration import takes any value from 10 to 3600 seconds).
Holding PWR to switch off works with the screen dark too.

## Buttons and power

**BOOT** and **PWR** both report click, double click and long press (0.7s), each with its own sound. Set the volume,
or 0 to mute, under Settings › Sound or on the Device web page. **RST** always restarts the board, and holding BOOT while it resets enters
download mode.

On battery, press **PWR** to switch on; the firmware latches power on at boot and ignores that first press. Hold
**PWR** for 3 seconds to switch off (on USB power the board keeps running); on the way it goes home at 0.7s.
