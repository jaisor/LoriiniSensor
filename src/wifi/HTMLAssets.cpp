#include "wifi/HTMLAssets.h"

// name, SSID, signal %, MQTT status (HTML, may be empty), uptime h, m, s, name
const char htmlTop[] PROGMEM = R"=====(
<!doctype html>
<html lang="en" data-theme="dark">
  <head>
    <meta charset="utf-8">
    <meta name="viewport" content="width=device-width, initial-scale=1">
    <meta name="color-scheme" content="light dark" />
    <link rel="stylesheet" href="style.css" />
    <title>%s - Loriini Sensor</title>
    <script>
      document.addEventListener("DOMContentLoaded", function() {
        // Plain POST forms; pages with their own submit handling use forms without a method
        var form = document.querySelector("form[method]");
        if (!form) return;
        form.addEventListener("submit", function (event) {
          var data = this;
          var submit = data.querySelector("button[type='submit']");
          var label = submit.innerHTML;
          var d = data.getAttribute("delay");
          submit.setAttribute("aria-busy", true);
          submit.setAttribute("disabled", "");
          submit.innerHTML = "";
          fetch(data.getAttribute("action"), {
            method: data.getAttribute("method"),
            body: new FormData(data)
          }).then(function (res) {
              return res.text().then(function (text) {
                if (res.status >= 400) {
                  alert("Not saved: " + text);
                  submit.removeAttribute("aria-busy");
                  submit.removeAttribute("disabled");
                  submit.innerHTML = label;
                  throw null;
                }
                return text;
              });
            })
            .then(function (data) {
              console.log("Server response: " + data);
              setTimeout(function () {
                console.log("Reloading page after " + d + " ms");
                location.reload(true);
              }, d);
            })
            .catch((e) => {
              if (e === null) return; // rejected by the device, form left as is
              console.error(e);
              location.reload(true);
            });
          event.preventDefault();
        });
      });
    </script>
  </head>
  <body>
    <header class="container">
      <span>🛜 %s <b>%i%%</b> ▪ </span>
      %s
      <span>⌛<b>%02d:%02d:%02d</b></span>
      <nav>
        <ul><li>
          <hgroup>
            <h2><a href=".">🏠%s</a></h2>
            <p>Loriini Sensor</p>
          </hgroup>
        </li></ul>
        <ul><li>
          <details class="dropdown">
            <summary>⚙️</summary>
            <ul dir="rtl">
              <li><a href="wifi">WiFi 🛜</a></li>
              <li><a href="device">Device 📟</a></li>
              <li><a href="mqtt">MQTT 📡</a></li>
              <li><a href="update">Firmware update ⬆️</a></li>
            </ul>
          </details>
      </li></ul>
      </nav>
    </header>
    <main class="container">
)=====";

// version
const char htmlBottom[] PROGMEM = R"=====(
    </main>
    <footer class="container">
      <small>Version %s</small>
    </footer>
  </body>
</html>
)=====";

// version (asset links), I2C SDA pin, SCL pin (for the dashboard's "no sensors" hint), version,
// state, network label, SSID, IP, RSSI, signal %, local time, uptime d h m s, more time rows (HTML),
// system rows (HTML). The sensor dashboard is drawn by dashboard.js from /api.
const char htmlMain[] PROGMEM = R"=====(
      <link rel='stylesheet' href='dashboard.css?v=%s'>
      <h3>Sensors</h3>
      <section id='dash' data-sda='%d' data-scl='%d'><p><small>Loading...</small></p></section>
      <noscript><p><small>The sensor dashboard needs JavaScript; the values are in <a href="api">/api</a>.</small></p></noscript>
      <script src='dashboard.js?v=%s' defer></script>
      <h3>Status</h3>
      <fieldset>
        <legend><strong>🛜 Network</strong></legend>
        <label>State <kbd>%s</kbd></label>
        <br/>
        <label>%s <kbd>%s</kbd></label>
        <br/>
        <label>IP address <kbd>%s</kbd></label>
        <br/>
        <label>Signal <kbd>%d dBm</kbd> <kbd>%d%%</kbd></label>
      </fieldset>
      <fieldset>
        <legend><strong>🕒 Time</strong></legend>
        <label>Local time <kbd>%s</kbd></label>
        <br/>
        <label>Uptime <kbd>%ud %02u:%02u:%02u</kbd></label>
        %s
      </fieldset>
      <fieldset>
        <legend><strong>📟 System</strong></legend>
        %s
      </fieldset>
      <p><small>JSON: <a href="api">/api</a> (status), /api/history?id=&lt;sensor id&gt; (graph history), <a href="config">/config</a> (settings)</small></p>
)=====";

// SSID, power options
const char htmlWifi[] PROGMEM = R"=====(
      <h3>WiFi Settings</h3>
      <form method='POST' action='wifi' enctype='application/x-www-form-urlencoded' delay='10000'>
        <fieldset>
          <label>
            Networks nearby
            <select id='nets' disabled><option value=''>Scanning...</option></select>
            <sub><small><span id='scanNote'>Pick one, or type the name below</span> <a href='#' id='rescan'>Scan again</a></small></sub>
          </label>
          <label>
            Access point name (SSID)
            <input type='text' id='ssid' name='ssid' value='%s' autocomplete='off'>
          </label>
          <label>WPA2 password
            <input type='password' id='pass' name='password' minlength='8' maxlength='62' autocomplete='off' required>
          </label>
          <label>
            <input type='checkbox' role='switch' id='showPass'>
            Show password
          </label>
          <label>
            WiFi Power
            <select id='wifiPower' name='wifiPower'>
              %s
            </select>
            <sub><small>Transmit power; lower it if the device is close to the access point</small></sub>
          </label>
        </fieldset>
        <button type='submit' value='Submit'>Connect...</button>
      </form>
      <script>
        (function () {
          var nets = document.getElementById('nets'), ssid = document.getElementById('ssid'),
            pass = document.getElementById('pass'), note = document.getElementById('scanNote'), polls = 0, timer;
          function bars(rssi) {
            var n = rssi >= -55 ? 4 : rssi >= -67 ? 3 : rssi >= -78 ? 2 : 1;
            return '▂▄▆█'.slice(0, n);
          }
          // An open network has no password; anything else needs a WPA2 one
          function needPassword(need) {
            pass.required = need;
            if (need) { pass.setAttribute('minlength', '8'); } else { pass.removeAttribute('minlength'); }
          }
          function match() {
            nets.value = ssid.value;
            if (nets.selectedIndex < 0) { nets.selectedIndex = 0; }
          }
          function fill(list) {
            nets.textContent = '';
            nets.add(new Option(list.length ? 'Choose a network (' + list.length + ' found)' : 'No networks found', ''));
            list.forEach(function (n) {
              var o = new Option(n.ssid + ' · ' + bars(n.rssi) + ' ' + n.rssi + ' dBm' + (n.open ? ' · open' : ''), n.ssid);
              o.setAttribute('data-open', n.open ? '1' : '');
              nets.add(o);
            });
            nets.disabled = !list.length;
            match();
          }
          function load(refresh) {
            clearTimeout(timer);
            fetch('wifi/scan' + (refresh ? '?refresh=1' : ''), { cache: 'no-store' })
              .then(function (r) { return r.json(); })
              .then(function (d) {
                if (d.networks.length || !d.scanning) { fill(d.networks); }
                if (d.scanning && ++polls < 20) {
                  note.textContent = 'Scanning...';
                  timer = setTimeout(load, 1500);
                } else {
                  polls = 0;
                  note.textContent = 'Pick one, or type the name below';
                }
              })
              .catch(function () { note.textContent = 'Scan failed'; polls = 0; });
          }
          nets.addEventListener('change', function () {
            if (!nets.value) { return; }
            ssid.value = nets.value;
            var open = nets.options[nets.selectedIndex].getAttribute('data-open') === '1';
            needPassword(!open);
            if (!open) { pass.focus(); }
          });
          ssid.addEventListener('input', function () { match(); needPassword(true); });
          document.getElementById('rescan').addEventListener('click', function (e) {
            e.preventDefault();
            polls = 0;
            load(true);
          });
          // No name: not sent with the form
          document.getElementById('showPass').addEventListener('change', function () {
            pass.type = this.checked ? 'text' : 'password';
          });
          load(false);
        })();
      </script>
)=====";

// board, chip model, revision, flash MB, PSRAM MB, MAC, name, timezone options; then the optional parts
// below, and htmlDeviceBottom
const char htmlDeviceTop[] PROGMEM = R"=====(
      <h3>Device Settings</h3>
      <fieldset>
        <legend><strong>🔩 Hardware</strong></legend>
        <label>Board <kbd>%s</kbd></label>
        <br/>
        <label>Chip <kbd>%s</kbd> rev <kbd>%u</kbd></label>
        <br/>
        <label>Flash <kbd>%u MB</kbd> PSRAM <kbd>%u MB</kbd></label>
        <br/>
        <label>MAC address <kbd>%s</kbd></label>
      </fieldset>
      <form method='POST' action='device' enctype='application/x-www-form-urlencoded' delay='500'>
        <fieldset>
          <label>
            Device name
            <input type='text' id='deviceName' name='deviceName' value='%s' maxlength='127'>
          </label>
          <label>
            Timezone
            <select name='timezone' id='timezone'>
              %s
            </select>
          </label>
)=====";

// brightness min, brightness value, brightness value (label), screen saver options
const char htmlDeviceScreen[] PROGMEM = R"=====(
          <label>
            Screen brightness
            <input type='range' id='screenBrightness' name='screenBrightness' min='%d' max='100' value='%d'
              oninput='document.getElementById("brightnessValue").textContent = this.value'>
            <sub><small><span id='brightnessValue'>%d</span>%%</small></sub>
          </label>
          <label>
            Screen saver
            <select name='screenSaverSec' id='screenSaverSec'>
              %s
            </select>
            <sub><small>Without a button press or touch for this long the screen goes dark, dimming to half
              brightness halfway there. The press or touch that wakes it does nothing else.</small></sub>
          </label>
)=====";

// volume, volume (label)
const char htmlDeviceSound[] PROGMEM = R"=====(
          <label>
            Button sounds volume
            <input type='range' id='buzzerVolume' name='buzzerVolume' min='0' max='100' value='%d'
              oninput='document.getElementById("volumeValue").textContent = this.value'>
            <sub><small><span id='volumeValue'>%d</span>%% - 0 turns button sounds off</small></sub>
          </label>
)=====";

// sleep options, MQTT note (HTML), config topic, board note (HTML)
const char htmlDeviceSleep[] PROGMEM = R"=====(
          <label>
            Deep sleep
            <select name='deepSleepDurationSec' id='deepSleepDurationSec'>
              %s
            </select>
            <sub><small>Saves battery: once every sensor has been published over MQTT the device sleeps this long,
              then wakes, measures and publishes again. %s
              Asleep, this page can't be reached: the device stays awake for a minute after power on or reset,
              and for two minutes after any page is opened. To turn sleep off without catching it awake, publish
              <code>{"deepSleepDurationSec":0}</code> (retained) to <code>%s</code>, or factory reset it. %s</small></sub>
          </label>
)=====";

// detected sensors (HTML), I2C SDA pin, SCL pin, INA219 shunt mOhm, INA3221 shunt mOhm, export file name
const char htmlDeviceBottom[] PROGMEM = R"=====(
        </fieldset>
        <fieldset>
          <legend><strong>📈 Sensors</strong></legend>
          <label>Detected %s</label>
          <sub><small>Found automatically on the I2C bus (SDA GPIO %d, SCL GPIO %d, 3.3V): INA219, INA3221, BME280,
            BMP280, BME680, BME688, AHT10, AHT20. Several at once work as long as their addresses differ.</small></sub>
          <br/><br/>
          <label>
            INA219 shunt resistor (milliohm)
            <input type='number' id='ina219ShuntMilliOhm' name='ina219ShuntMilliOhm' min='1' max='10000' value='%u'>
            <sub><small>Common breakout boards have an R100 (100 milliohm) shunt: up to 3.2A at 0.1mA steps</small></sub>
          </label>
          <label>
            INA3221 shunt resistors (milliohm, all channels)
            <input type='number' id='ina3221ShuntMilliOhm' name='ina3221ShuntMilliOhm' min='1' max='10000' value='%u'>
            <sub><small>Common boards have R100 (100 milliohm) shunts: up to 1.6A at 0.4mA steps</small></sub>
          </label>
        </fieldset>
        <button type='submit' value='Submit'>Save</button>
      </form>
      <h3>Backup</h3>
      <fieldset>
        <legend><strong>💾 Configuration file</strong></legend>
        <p><small>Device, time, screen, sound, sleep, sensor and MQTT settings as JSON. The WiFi and MQTT passwords are never exported.</small></p>
        <a href='config' download='%s.json' role='button' class='secondary'>Export</a>
        <br/><br/>
        <label>
          Import from file
          <input type='file' id='importFile' accept='.json,application/json'>
        </label>
        <label>
          <input type='checkbox' id='importWifi'>
          Also import the WiFi network (SSID and power)
        </label>
        <button type='button' id='importButton'>Import and reboot...</button>
        <small id='importStatus'></small>
      </fieldset>
      <h3>Maintenance</h3>
      <fieldset>
        <button type='button' class='secondary' id='rebootButton'>Reboot</button>
        <button type='button' class='contrast' id='resetButton'>Factory reset...</button>
      </fieldset>
      <script>
        function post(url, confirmText) {
          if (confirmText && !confirm(confirmText)) return;
          fetch(url, { method: 'POST' }).finally(function () {
            setTimeout(function () { location.href = '.'; }, 8000);
          });
        }
        document.getElementById('rebootButton').addEventListener('click', function () { post('reboot'); });
        document.getElementById('resetButton').addEventListener('click', function () {
          post('factory_reset', 'Erase all settings, including WiFi, and reboot into setup mode?');
        });
        document.getElementById('importButton').addEventListener('click', function () {
          var button = this;
          var status = document.getElementById('importStatus');
          var file = document.getElementById('importFile').files[0];
          if (!file) {
            status.textContent = 'Choose a configuration file first';
            return;
          }
          file.text().then(function (text) {
            var config = JSON.parse(text);
            if (!config || typeof config !== 'object' || Array.isArray(config)) {
              throw new Error('not a configuration object');
            }
            if (!document.getElementById('importWifi').checked) {
              ['wifiSsid', 'wifiPassword', 'wifiPower'].forEach(function (k) { delete config[k]; });
            }
            button.setAttribute('aria-busy', 'true');
            button.disabled = true;
            status.textContent = '';
            return fetch('config', {
              method: 'POST',
              headers: { 'Content-Type': 'application/json' },
              body: JSON.stringify(config)
            });
          }).then(function (res) {
            return res.text().then(function (text) {
              if (!res.ok) throw new Error(text);
              status.textContent = 'Imported, rebooting...';
              setTimeout(function () { location.reload(); }, 10000);
            });
          }).catch(function (e) {
            status.textContent = 'Import failed: ' + e.message;
            button.removeAttribute('aria-busy');
            button.disabled = false;
          });
        });
      </script>
)=====";

// status icon, status text, server, port, user, password placeholder, base topic, discovery checked,
// interval, max interval, full base topic x5, discovery prefix, discovery node
const char htmlMqtt[] PROGMEM = R"=====(
      <h3>MQTT and Home Assistant</h3>
      <fieldset>
        <legend><strong>📡 Connection</strong></legend>
        <label>Status %s <kbd>%s</kbd></label>
      </fieldset>
      <form method='POST' action='mqtt' enctype='application/x-www-form-urlencoded' delay='1500'>
        <fieldset>
          <label>
            MQTT server
            <input type='text' id='mqttServer' name='mqttServer' value='%s' maxlength='127' placeholder='e.g. homeassistant.local - blank turns MQTT off'>
          </label>
          <label>
            Port
            <input type='number' id='mqttPort' name='mqttPort' value='%u' min='1' max='65535'>
          </label>
          <label>
            Username
            <input type='text' id='mqttUser' name='mqttUser' value='%s' maxlength='63' autocomplete='off' placeholder='blank for anonymous'>
          </label>
          <label>
            Password
            <input type='password' id='mqttPassword' name='mqttPassword' maxlength='63' autocomplete='new-password' placeholder='%s'>
          </label>
          <label>
            Base topic
            <input type='text' id='mqttTopic' name='mqttTopic' value='%s' maxlength='63'>
            <sub><small>The device id is appended to keep devices apart</small></sub>
          </label>
          <label>
            <input type='checkbox' role='switch' id='mqttDiscovery' name='mqttDiscovery' %s>
            Home Assistant discovery
            <br/><sub><small>Adds the device to Home Assistant with an entity per sensor value, plus signal and battery.
              Sensors that are plugged in show up by themselves; unplugged for a minute, they are removed.</small></sub>
          </label>
          <label>
            Publish interval (seconds)
            <input type='number' id='mqttIntervalSec' name='mqttIntervalSec' value='%u' min='1' max='%d'>
            <sub><small>Each value sent is the average of the readings since the last one</small></sub>
          </label>
        </fieldset>
        <button type='submit' value='Submit'>Save and reconnect</button>
      </form>
      <h3>Topics</h3>
      <fieldset>
        <p><small>
          <code>%s/availability</code> online / offline<br/>
          <code>%s/json</code> device: IP, signal, battery, memory (every minute)<br/>
          <code>%s/&lt;sensor&gt;/state</code> values, the same fields as in <a href='api'>/api</a>;
            <code>&lt;sensor&gt;</code> is model and address, e.g. <code>bme280_76</code><br/>
          <code>%s/&lt;sensor&gt;/availability</code> online / offline as the sensor answers<br/>
          <code>%s/config</code> configuration JSON in, the same fields as the backup file (WiFi changes reboot)<br/>
          Discovery: <code>%s/sensor/%s/&lt;entity&gt;/config</code>
        </small></p>
      </fieldset>
)=====";
