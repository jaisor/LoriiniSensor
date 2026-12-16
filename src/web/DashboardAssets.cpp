#include "web/DashboardAssets.h"

// Top of the status page: the dashboard, drawn by dashboard.js from /api. printf template (a literal
// percent sign is %%): version (asset links), I2C SDA pin, SCL pin (for the "no sensors" hint), version
const char htmlDashboard[] PROGMEM = R"=====(
      <link rel='stylesheet' href='dashboard.css?v=%s'>
      <h3>Sensors</h3>
      <section id='dash' data-sda='%d' data-scl='%d'><p><small>Loading...</small></p></section>
      <noscript><p><small>The sensor dashboard needs JavaScript; the values are in <a href="api">/api</a>.</small></p></noscript>
      <script src='dashboard.js?v=%s' defer></script>
)=====";

// The Device page's sensor section, above the settings. printf template: detected sensors (HTML),
// I2C SDA pin, SCL pin
const char htmlDeviceSensors[] PROGMEM = R"=====(
      <fieldset>
        <legend><strong>📈 Sensors</strong></legend>
        <label>Detected %s</label>
        <sub><small>Found automatically on the I2C bus (SDA GPIO %d, SCL GPIO %d, 3.3V): INA219, INA3221, BME280,
          BMP280, BME680, BME688, AHT10, AHT20. Several at once work as long as their addresses differ.
          Graph history: <code>/api/history?id=&lt;sensor id&gt;</code>.</small></sub>
      </fieldset>
)=====";

// The status page's sensor dashboard, served as /dashboard.css and /dashboard.js (linked with
// ?v=<version>, so a firmware update isn't hidden by the browser's cache). Not printf templates: a
// percent sign is written as is. Pico CSS variables give the colors, so it follows the page's theme.

const char cssDashboard[] PROGMEM = R"=====(
#dash { margin-bottom: var(--pico-spacing); }
.sn { padding-top: .75rem; padding-bottom: .75rem; margin-bottom: var(--pico-spacing); }
.sn details { margin: 0; padding: 0; border: 0; }
.sn summary { display: flex; align-items: baseline; gap: .6rem; font-weight: 600; }
.sn summary small { color: var(--pico-muted-color); font-weight: 400; }
.sn .st { margin-left: auto; font-size: .8rem; font-weight: 400; color: var(--pico-muted-color); }
.sn .st.bad { color: var(--pico-del-color); }
.sn-b { margin-top: .5rem; }
.sr { border-top: 1px solid var(--pico-muted-border-color); padding: .6rem 0; }
.sr:first-child { border-top: 0; }
.sr-label { font-size: .75rem; text-transform: uppercase; letter-spacing: .06em; color: var(--pico-muted-color); }
.sr-label:empty { display: none; }
.sr-cells { display: grid; grid-template-columns: repeat(auto-fit, minmax(18.5rem, 1fr)); gap: .5rem 2rem; }
/* A fixed value column, so the graphs of a card line up */
.sc { display: grid; grid-template-columns: 10.5rem 1fr; gap: 1rem; align-items: center; }
.sc-name { font-size: .8rem; color: var(--pico-muted-color); }
.sc-num { font-size: 2.4rem; font-weight: 600; line-height: 1.1; font-variant-numeric: tabular-nums; white-space: nowrap; }
.sc-unit { font-size: 1rem; font-weight: 400; color: var(--pico-muted-color); margin-left: .3rem; }
.sc-note { font-size: .75rem; color: var(--pico-del-color); }
.sc-note:empty { display: none; }
.sc svg { display: block; width: 100%; height: 3.5rem; overflow: visible; touch-action: pan-y; cursor: crosshair; }
.sc .ln { fill: none; stroke: var(--pico-primary); stroke-width: 2; vector-effect: non-scaling-stroke; stroke-linejoin: round; stroke-linecap: round; }
.sc .ar { fill: var(--pico-primary); opacity: .12; }
.sc .cx { stroke: var(--pico-muted-color); stroke-width: 1; vector-effect: non-scaling-stroke; visibility: hidden; }
.sc-cap { display: flex; justify-content: space-between; gap: .5rem; font-size: .72rem; color: var(--pico-muted-color); font-variant-numeric: tabular-nums; }
.sr.off .sc, #dash.stale .sc-num { opacity: .45; }
@media (max-width: 576px) {
  .sr-cells { grid-template-columns: 1fr; }
  .sc { grid-template-columns: 9rem 1fr; }
  .sc-num { font-size: 2rem; }
}
)=====";

const char jsDashboard[] PROGMEM = R"=====(
// A card per sensor from /api (polled every second): a row per value (environment) or channel (power),
// each value big with a graph of the last 10 minutes beside it. The graphs start with the history the
// device keeps (/api/history: 10 min of environment values, 20 s of current) and grow from the polls.
(function () {
  var WIN = 600000, POLL_MS = 1000, GAP_MS = 20000, STALE_MS = 5000, TIMEOUT_MS = 6000, SEED_TRIES = 4;
  var ENV = [['temperature_c', 'Temperature'], ['humidity_pct', 'Humidity'], ['pressure_hpa', 'Pressure'], ['gas_ohm', 'Gas resistance']];
  var POWER = [['current_a', 'Current'], ['voltage_v', 'Voltage'], ['power_w', 'Power']];
  var dash = document.getElementById('dash');
  var mode = 'loading';
  var cards = {};    // sensor id -> card
  var series = {};   // 'id/channel/key' -> { t: [ms], v: [value or null] }
  var seedQueue = [], seeding = false, busy = false, lastOk = Date.now();

  // Given up on after a while: the browser would wait minutes for an answer that stalled, with no polls
  // meanwhile (and a device set to deep sleep goes to sleep without them)
  function getJson(url) {
    var c = new AbortController(), timer = setTimeout(function () { c.abort(); }, TIMEOUT_MS);
    function done() { clearTimeout(timer); }
    var p = fetch(url, { signal: c.signal }).then(function (r) {
      if (!r.ok) { var e = new Error(r.status); e.status = r.status; throw e; }
      return r.json();
    });
    p.then(done, done);
    return p;
  }

  function dec(x) { var a = Math.abs(x); return x.toFixed(a < 10 ? 2 : a < 100 ? 1 : 0); }
  // [number, unit] as shown
  function fmt(k, x) {
    if (x === null || x === undefined || isNaN(x)) return ['–', ''];
    var a = Math.abs(x), r;
    switch (k) {
      case 'temperature_c': r = [x.toFixed(1), '°C']; break;
      case 'humidity_pct': r = [x.toFixed(1), '%']; break;
      case 'pressure_hpa': r = [x.toFixed(1), 'hPa']; break;
      case 'gas_ohm': r = a >= 1e6 ? [(x / 1e6).toFixed(2), 'MΩ'] : [(x / 1e3).toFixed(1), 'kΩ']; break;
      case 'current_a': r = a >= 1 ? [x.toFixed(3), 'A'] : [dec(x * 1e3), 'mA']; break;
      case 'voltage_v': r = [x.toFixed(a >= 10 ? 2 : 3), 'V']; break;
      case 'power_w': r = a >= 1 ? [x.toFixed(a >= 10 ? 2 : 3), 'W'] : [dec(x * 1e3), 'mW']; break;
      default: r = [String(x), ''];
    }
    if (Number(r[0]) === 0) r[0] = r[0].replace('-', '');
    return r;
  }
  function range(k, lo, hi) {
    var a = fmt(k, lo), b = fmt(k, hi);
    return a[1] === b[1] ? a[0] + ' – ' + b[0] + ' ' + b[1] : a.join(' ') + ' – ' + b.join(' ');
  }
  function spanText(ms) {
    var s = Math.round(ms / 1000);
    return s < 90 ? s + ' s' : Math.round(s / 60) + ' min';
  }

  function push(key, t, v) {
    var s = series[key] || (series[key] = { t: [], v: [] });
    if (v === null && (!s.v.length || s.v[s.v.length - 1] === null)) return;
    s.t.push(t); s.v.push(v);
    while (s.t.length && s.t[0] < t - WIN) { s.t.shift(); s.v.shift(); }
  }
  // Device history (oldest first, the newest point ended at 'end') goes before what the polls have
  function prepend(key, vals, end, step) {
    var s = series[key] || (series[key] = { t: [], v: [] });
    var first = s.t.length ? s.t[0] : Infinity, from = Date.now() - WIN, t = [], v = [];
    for (var i = 0; i < vals.length; i++) {
      var ti = end - (vals.length - 1 - i) * step;
      if (ti < first && ti > from) { t.push(ti); v.push(vals[i]); }
    }
    s.t = t.concat(s.t); s.v = v.concat(s.v);
  }
  function seed(id) { seedQueue.push({ id: id, tries: 0 }); nextSeed(); }
  function nextSeed() {
    if (seeding || !seedQueue.length) return;
    var q = seedQueue.shift(), id = q.id;
    seeding = true;
    getJson('api/history?id=' + id).then(function (h) {
      if (!cards[id]) return;
      var end = Date.now() - h.age_ms;
      (h.channels || []).forEach(function (c, ch) { prepend(id + '/' + ch + '/current_a', c.current_a, end, h.step_ms); });
      for (var k in h.values || {}) prepend(id + '/0/' + k, h.values[k], end, h.step_ms);
      cards[id].cells.forEach(function (cell) { draw(cell, Date.now()); });
    }).catch(function (e) {
      if (e.status !== 404 && ++q.tries < SEED_TRIES) seedQueue.push(q);   // The device was busy
    }).then(function () { seeding = false; setTimeout(nextSeed, q.tries ? POLL_MS : 0); });
  }

  function draw(cell, now) {
    var s = series[cell.sk], lo = Infinity, hi = -Infinity, i;
    var t0 = s && s.t.length ? Math.max(s.t[0], now - WIN) : now, span = Math.max(now - t0, 1);
    if (s) for (i = 0; i < s.t.length; i++) {
      if (s.t[i] >= t0 && s.v[i] !== null) { lo = Math.min(lo, s.v[i]); hi = Math.max(hi, s.v[i]); }
    }
    cell.view = null;
    if (!s || lo === Infinity || s.t.length < 2) {
      cell.ln.setAttribute('d', ''); cell.ar.setAttribute('d', '');
      if (!cell.hover) { cell.capL.textContent = ''; cell.capR.textContent = 'collecting…'; }
      return;
    }
    var pad = hi > lo ? (hi - lo) * 0.1 : Math.max(Math.abs(hi) * 0.05, 1e-3);
    var y0 = lo - pad, yr = hi - lo + 2 * pad, line = '', area = '', seg = [], prev = 0;
    function flush() {
      if (seg.length > 1) {
        var pts = seg.map(function (p) { return p[0] + ',' + p[1]; }).join('L');
        line += 'M' + pts;
        area += 'M' + seg[0][0] + ',40L' + pts + 'L' + seg[seg.length - 1][0] + ',40Z';
      }
      seg = [];
    }
    for (i = 0; i < s.t.length; i++) {
      if (s.t[i] < t0) continue;
      if (s.v[i] === null) { flush(); continue; }
      if (seg.length && s.t[i] - prev > GAP_MS) flush();
      seg.push([((s.t[i] - t0) / span * 100).toFixed(2), (40 - (s.v[i] - y0) / yr * 40).toFixed(2)]);
      prev = s.t[i];
    }
    flush();
    cell.ln.setAttribute('d', line); cell.ar.setAttribute('d', area);
    cell.view = { s: s, t0: t0, span: span };
    cell.svg.setAttribute('aria-label', 'Last ' + spanText(span) + ': ' + range(cell.key, lo, hi));
    if (!cell.hover) { cell.capL.textContent = range(cell.key, lo, hi); cell.capR.textContent = spanText(span); }
  }
  // Hovering (or touching) a graph shows the value at that time
  function hover(cell, e) {
    var v = cell.view;
    if (!v) return;
    var b = cell.svg.getBoundingClientRect(), f = Math.min(Math.max((e.clientX - b.left) / b.width, 0), 1);
    var t = v.t0 + f * v.span, best = -1;
    for (var i = 0; i < v.s.t.length; i++) {
      if (v.s.t[i] < v.t0 || v.s.v[i] === null) continue;
      if (best < 0 || Math.abs(v.s.t[i] - t) < Math.abs(v.s.t[best] - t)) best = i;
    }
    if (best < 0) return;
    var x = ((v.s.t[best] - v.t0) / v.span * 100).toFixed(2);
    cell.hover = true;
    cell.cx.setAttribute('x1', x); cell.cx.setAttribute('x2', x);
    cell.cx.style.visibility = 'visible';
    cell.capL.textContent = fmt(cell.key, v.s.v[best]).join(' ');
    cell.capR.textContent = new Date(v.s.t[best]).toLocaleTimeString();
  }
  function unhover(cell) {
    cell.hover = false;
    cell.cx.style.visibility = 'hidden';
    draw(cell, Date.now());
  }

  // Rows of the card: a value each (environment), a channel each (power)
  function layout(card, s) {
    var rows = [];
    if (s.kind === 'power') {
      card.nch = Math.max(card.nch, s.channels ? s.channels.length : 0);
      for (var ch = 0; ch < card.nch; ch++) rows.push({ label: card.nch > 1 ? 'Channel ' + (ch + 1) : '', ch: ch, cells: POWER });
    } else {
      ENV.forEach(function (e) {
        if (s[e[0]] !== undefined) card.keys[e[0]] = true;
        if (card.keys[e[0]]) rows.push({ label: '', ch: 0, cells: [e] });
      });
    }
    return rows;
  }
  function build(card, rows) {
    card.cells = []; card.rows = [];
    if (!rows.length) {
      card.body.innerHTML = "<p><small>Waiting for the first reading…</small></p>";
      return;
    }
    card.body.innerHTML = rows.map(function (r) {
      return "<div class='sr'><div class='sr-label'></div><div class='sr-cells'>" + r.cells.map(function (c) {
        return "<div class='sc'><div><div class='sc-name'>" + c[1] + "</div><div class='sc-num'><span></span><span class='sc-unit'></span></div>"
          + "<div class='sc-note'></div></div><div><svg viewBox='0 0 100 40' preserveAspectRatio='none' role='img'>"
          + "<path class='ar'/><path class='ln'/><line class='cx' y1='0' y2='40'/></svg>"
          + "<div class='sc-cap'><span></span><span></span></div></div></div>";
      }).join('') + "</div></div>";
    }).join('');
    var rowEls = card.body.querySelectorAll('.sr');
    rows.forEach(function (r, ri) {
      card.rows.push({ el: rowEls[ri], label: rowEls[ri].querySelector('.sr-label'), text: r.label, ch: r.ch });
      var cellEls = rowEls[ri].querySelectorAll('.sc');
      r.cells.forEach(function (c, ci) {
        var el = cellEls[ci], spans = el.querySelectorAll('.sc-num span'), caps = el.querySelectorAll('.sc-cap span');
        var cell = { key: c[0], ch: r.ch, sk: card.id + '/' + r.ch + '/' + c[0], num: spans[0], unit: spans[1],
          note: el.querySelector('.sc-note'), svg: el.querySelector('svg'), ln: el.querySelector('.ln'),
          ar: el.querySelector('.ar'), cx: el.querySelector('.cx'), capL: caps[0], capR: caps[1], hover: false };
        cell.svg.addEventListener('pointermove', function (e) { hover(cell, e); });
        cell.svg.addEventListener('pointerdown', function (e) { hover(cell, e); });
        cell.svg.addEventListener('pointerleave', function () { unhover(cell); });
        card.cells.push(cell);
      });
    });
  }
  function makeCard(s) {
    var el = document.createElement('article'), key = 'dash-closed-' + s.model + '-' + s.address;
    el.className = 'sn';
    el.innerHTML = "<details><summary><span></span><small></small><span class='st'></span></summary><div class='sn-b'></div></details>";
    var details = el.querySelector('details');
    // Collapsed cards stay collapsed across visits (storage may be unavailable: then they don't)
    try { details.open = !localStorage.getItem(key); } catch (e) { details.open = true; }
    details.addEventListener('toggle', function () {
      try { if (details.open) localStorage.removeItem(key); else localStorage.setItem(key, '1'); } catch (e) {}
    });
    var spans = el.querySelectorAll('summary > *');
    seed(s.id);
    return { id: s.id, el: el, title: spans[0], addr: spans[1], status: spans[2], body: el.querySelector('.sn-b'),
      keys: {}, nch: 0, sig: null, cells: [], rows: [] };
  }

  function value(s, cell) {
    if (s.kind === 'power') {
      var c = s.channels && s.channels[cell.ch];
      return c ? c[cell.key] : undefined;
    }
    return s[cell.key];
  }
  function update(j) {
    var list = j.sensors || [], now = Date.now(), seen = {};
    if (!list.length) {
      if (mode !== 'none') {
        dash.innerHTML = "<p><small>No sensors found. Connect them to the I2C bus (SDA GPIO " + dash.dataset.sda
          + ", SCL GPIO " + dash.dataset.scl + ", 3.3V): they are detected within seconds.</small></p>";
        cards = {}; series = {}; mode = 'none';
      }
      return;
    }
    if (mode !== 'cards') { dash.innerHTML = ''; mode = 'cards'; }
    list.forEach(function (s, i) {
      seen[s.id] = true;
      var card = cards[s.id] || (cards[s.id] = makeCard(s));
      if (dash.children[i] !== card.el) dash.insertBefore(card.el, dash.children[i] || null);
      card.title.textContent = s.name;
      card.addr.textContent = '0x' + s.address.toString(16).toUpperCase();
      var online = s.status === 'ok', has = online && (s.channels || ENV.some(function (e) { return s[e[0]] !== undefined; }));
      card.status.textContent = !online ? '⚠ Not responding' : has ? '' : 'Reading…';
      card.status.classList.toggle('bad', !online);

      var rows = layout(card, s), sig = rows.map(function (r) { return r.label + ':' + r.cells.length; }).join('|');
      if (sig !== card.sig) { card.sig = sig; build(card, rows); }

      card.rows.forEach(function (r) {
        var c = s.channels && s.channels[r.ch], off = !!c && c.connected === false;
        r.el.classList.toggle('off', off);
        r.label.textContent = [r.text, off ? 'Not connected (no voltage)' : ''].filter(Boolean).join(' · ');
      });
      card.cells.forEach(function (cell) {
        var v = value(s, cell), f = fmt(cell.key, v);
        push(cell.sk, now, v === undefined ? null : v);
        cell.num.textContent = f[0];
        cell.unit.textContent = f[1];
        var c = s.channels && s.channels[cell.ch];
        cell.note.textContent = cell.key === 'current_a' && c && c.over_range ? 'Over range: at least this' : '';
        draw(cell, now);
      });
    });
    for (var id in cards) {
      if (seen[id]) continue;
      dash.removeChild(cards[id].el);
      delete cards[id];
      for (var k in series) if (k.indexOf(id + '/') === 0) delete series[k];
    }
  }

  function poll() {
    dash.classList.toggle('stale', Date.now() - lastOk > STALE_MS);
    if (busy) return;
    busy = true;
    getJson('api').then(function (j) {
      lastOk = Date.now();
      update(j);
    }).catch(function () {}).then(function () { busy = false; });
  }
  poll();
  setInterval(poll, POLL_MS);
})();
)=====";
