// CSensorsModule's MQTT side: runs in the base's MQTT task (Module.h). The topics, payloads and entity
// ids are what Home Assistant and docs/grafana-dashboard.json know the sensors by: keep them as they are.
#include "SensorsModule.h"

#ifdef LORIINI_MQTT

void CSensorsModule::resetAverages(mqtt_sensor_t &slot) {
  for (uint8_t i = 0; i < MQTT_SENSOR_VALUES; i++) {
    slot.sum[i] = 0;
    slot.n[i] = 0;
  }
  for (uint8_t ch = 0; ch < POWER_MAX_CHANNELS; ch++) {
    slot.overRange[ch] = false;
  }
}

// Mirrors CSensors (under its lock, so nothing is deleted while read): new sensors get a slot, new
// samples are added to the averages, and slots of dropped sensors are removed along with their topics
void CSensorsModule::mqttSample(CMqtt &mqtt) {
  for (auto &slot : slots) {
    slot.seen = false;
  }

  sensors.forEach([this](const CSensor &s) {
    mqtt_sensor_t *slot = nullptr;
    for (auto &existing : slots) {
      if (existing.id == s.getId()) { slot = &existing; break; }
    }
    if (!slot) {
      mqtt_sensor_t added = {};
      added.id = s.getId();
      added.model = s.getModel();
      added.kind = s.getKind();
      added.address = s.getAddress();
      snprintf(added.key, sizeof(added.key), "%s_%02x", SENSOR_modelId(s.getModel()), s.getAddress());
      snprintf(added.label, sizeof(added.label), "%s 0x%02X", s.getName(), s.getAddress());
      if (added.kind == SensorKind::POWER) {
        added.channels = static_cast<const CPowerSensor&>(s).getChannelCount();
      } else {
        const CEnvSensor &e = static_cast<const CEnvSensor&>(s);
        for (uint8_t v = 0; v < ENV_VALUE_COUNT; v++) {
          if (e.has((EnvValue)v)) added.values |= ENV_BIT(v);
        }
      }
      added.online = s.isOnline();
      added.sample = s.getSample() - 1;   // Take the current values in below
      for (uint8_t i = 0; i < MQTT_SENSOR_VALUES; i++) added.last[i] = NAN;
      resetAverages(added);
      slots.push_back(added);
      slot = &slots.back();
      Log.infoln("MQTT: sensor %s as '%s'", slot->label, slot->key);
    }

    slot->seen = true;
    if (slot->online != s.isOnline()) {
      slot->online = s.isOnline();
      slot->availabilityDirty = true;
      resetAverages(*slot);   // Start over once it answers again
    }
    if (s.hasValues() && s.getSample() != slot->sample) {
      slot->sample = s.getSample();
      accumulate(*slot, s);
    }
  });

  for (auto it = slots.begin(); it != slots.end();) {
    if (it->seen) {
      ++it;
      continue;
    }
    Log.infoln("MQTT: sensor '%s' dropped", it->key);
    if (mqtt.isUp()) {
      remove(mqtt, *it);
    }
    it = slots.erase(it);
  }
}

void CSensorsModule::mqttConnected(CMqtt &mqtt) {
  for (auto &slot : slots) {
    slot.announced = false;
    slot.published = false;
    resetAverages(slot);   // Samples from before the connection: send the latest values instead
  }
}

void CSensorsModule::mqttRediscover(CMqtt &mqtt) {
  for (auto &slot : slots) {
    slot.announced = false;
  }
}

// Every interval; and a sensor not sent since connecting goes out with its first values
void CSensorsModule::mqttPublish(CMqtt &mqtt, bool due, bool force) {
  for (auto &slot : slots) {
    if (!slot.announced) {
      announce(mqtt, slot);
    } else if (slot.availabilityDirty) {
      publishAvailability(mqtt, slot);
    }
  }
  for (auto &slot : slots) {
    if ((due || !slot.published) && publishState(mqtt, slot, force)) {
      slot.published = true;
    }
  }
}

bool CSensorsModule::mqttReported() {
  for (auto &slot : slots) {
    if (slot.online && (!slot.announced || !slot.published)) {
      return false;
    }
  }
  return true;
}

void CSensorsModule::mqttEntities(std::function<void(const char *objectId)> f) {
  for (auto &slot : slots) {
    forEachEntity(slot, [&f](const mqtt_entity_t &e) { f(e.objectId); });
  }
}

void CSensorsModule::mqttTelemetry(JsonObject json) {
  json["sensor_count"] = slots.size();
}

void CSensorsModule::accumulate(mqtt_sensor_t &slot, const CSensor &s) {
  if (slot.kind == SensorKind::POWER) {
    const CPowerSensor &p = static_cast<const CPowerSensor&>(s);
    for (uint8_t ch = 0; ch < slot.channels; ch++) {
      const power_reading_t &r = p.getReading(ch);
      const float v[3] = { r.voltage, r.current, r.power };
      for (uint8_t k = 0; k < 3; k++) {
        slot.sum[ch * 3 + k] += v[k];
        slot.n[ch * 3 + k]++;
        slot.last[ch * 3 + k] = v[k];
      }
      slot.overRange[ch] |= r.overRange;
      slot.lastOverRange[ch] = r.overRange;
      slot.connected[ch] = r.connected;
    }
  } else {
    const CEnvSensor &e = static_cast<const CEnvSensor&>(s);
    for (uint8_t v = 0; v < ENV_VALUE_COUNT; v++) {
      if (!(slot.values & ENV_BIT(v))) continue;
      float x = e.get((EnvValue)v);
      if (isnan(x)) continue;
      slot.sum[v] += x;
      slot.n[v]++;
      slot.last[v] = x;
    }
  }
}

// Entities of a sensor: voltage / current / power per channel, or the values the sensor has
void CSensorsModule::forEachEntity(const mqtt_sensor_t &slot, std::function<void(const mqtt_entity_t&)> f) const {
  if (slot.kind == SensorKind::POWER) {
    static const struct { const char *id, *field, *deviceClass, *unit; int8_t precision; } QUANTITIES[] = {
      { "voltage", "voltage_v", "voltage", "V", 2 },
      { "current", "current_a", "current", "A", 3 },
      { "power", "power_w", "power", "W", 2 },
    };
    for (uint8_t ch = 0; ch < slot.channels; ch++) {
      for (auto &q : QUANTITIES) {
        mqtt_entity_t e = {};
        if (slot.channels > 1) {
          snprintf(e.objectId, sizeof(e.objectId), "%s_ch%u_%s", slot.key, ch + 1, q.id);
          snprintf(e.name, sizeof(e.name), "%s CH%u %s", slot.label, ch + 1, q.id);
        } else {
          snprintf(e.objectId, sizeof(e.objectId), "%s_%s", slot.key, q.id);
          snprintf(e.name, sizeof(e.name), "%s %s", slot.label, q.id);
        }
        snprintf(e.valueTemplate, sizeof(e.valueTemplate), "{{ value_json.channels[%u].%s }}", ch, q.field);
        e.deviceClass = q.deviceClass;
        e.unit = q.unit;
        e.precision = q.precision;
        f(e);
      }
    }
  } else {
    static const struct { const char *id, *deviceClass, *unit; int8_t precision; const char *icon; } VALUES[ENV_VALUE_COUNT] = {
      { "temperature", "temperature", "°C", 1, nullptr },
      { "humidity", "humidity", "%", 1, nullptr },
      { "pressure", "atmospheric_pressure", "hPa", 1, nullptr },
      { "gas", nullptr, "Ω", 0, "mdi:air-filter" },   // Raw MOX resistance: no device class
    };
    for (uint8_t v = 0; v < ENV_VALUE_COUNT; v++) {
      if (!(slot.values & ENV_BIT(v))) continue;
      mqtt_entity_t e = {};
      snprintf(e.objectId, sizeof(e.objectId), "%s_%s", slot.key, VALUES[v].id);
      snprintf(e.name, sizeof(e.name), "%s %s", slot.label, v == (uint8_t)EnvValue::GAS ? "gas resistance" : VALUES[v].id);
      // A value a reading didn't have is left out: "None" makes it unknown rather than an error
      snprintf(e.valueTemplate, sizeof(e.valueTemplate), "{{ value_json.%s | default(None) }}", SENSOR_envValueId((EnvValue)v));
      e.deviceClass = VALUES[v].deviceClass;
      e.unit = VALUES[v].unit;
      e.precision = VALUES[v].precision;
      e.icon = VALUES[v].icon;
      f(e);
    }
  }
}

void CSensorsModule::announce(CMqtt &mqtt, mqtt_sensor_t &slot) {
  slot.announced = true;
  publishAvailability(mqtt, slot);
  if (!mqtt.discoveryEnabled()) return;
  String state = mqtt.topic(slot.key) + "/state";
  String availability = mqtt.topic(slot.key) + "/availability";
  forEachEntity(slot, [&](const mqtt_entity_t &e) { mqtt.publishDiscovery(e, state, &availability); });
  Log.noticeln("Published Home Assistant discovery for sensor %s", slot.label);
}

void CSensorsModule::remove(CMqtt &mqtt, const mqtt_sensor_t &slot) {
  forEachEntity(slot, [&](const mqtt_entity_t &e) { mqtt.removeDiscovery(e.objectId); });
  mqtt.publishEmpty(mqtt.topic(slot.key) + "/state");
  mqtt.publishEmpty(mqtt.topic(slot.key) + "/availability");
}

void CSensorsModule::publishAvailability(CMqtt &mqtt, mqtt_sensor_t &slot) {
  slot.availabilityDirty = false;
  mqtt.publish(mqtt.topic(slot.key) + "/availability", slot.online ? "online" : "offline", true);
}

// The average since the last publish; with force, the latest values when there was no new sample
bool CSensorsModule::publishState(CMqtt &mqtt, mqtt_sensor_t &slot, bool force) {
  bool fresh = false, known = false;
  for (uint8_t i = 0; i < MQTT_SENSOR_VALUES; i++) {
    if (slot.n[i]) fresh = true;
    if (!isnan(slot.last[i])) known = true;
  }
  if (!slot.online || !(fresh || (force && known))) {
    return false;   // Nothing new (or not answering, which its availability says)
  }

  auto value = [&slot](uint8_t i) -> float {
    return slot.n[i] ? (float)(slot.sum[i] / slot.n[i]) : slot.last[i];
  };

  JsonDocument doc;
  doc["model"] = SENSOR_modelId(slot.model);
  doc["name"] = SENSOR_modelName(slot.model);
  doc["address"] = slot.address;
  doc["kind"] = slot.kind == SensorKind::POWER ? "power" : "environment";
  doc["status"] = "ok";
  if (slot.kind == SensorKind::POWER) {
    doc["samples"] = slot.n[0];
    JsonArray channels = doc["channels"].to<JsonArray>();
    for (uint8_t ch = 0; ch < slot.channels; ch++) {
      JsonObject c = channels.add<JsonObject>();
      c["voltage_v"] = MQTT_round(value(ch * 3), 3);
      c["current_a"] = MQTT_round(value(ch * 3 + 1), 5);
      c["power_w"] = MQTT_round(value(ch * 3 + 2), 4);
      c["over_range"] = slot.n[ch * 3] ? slot.overRange[ch] : slot.lastOverRange[ch];
      c["connected"] = slot.connected[ch];
    }
  } else {
    static const uint8_t DECIMALS[ENV_VALUE_COUNT] = { 2, 2, 2, 0 };
    for (uint8_t v = 0; v < ENV_VALUE_COUNT; v++) {
      if (!(slot.values & ENV_BIT(v)) || isnan(value(v))) continue;
      doc[SENSOR_envValueId((EnvValue)v)] = MQTT_round(value(v), DECIMALS[v]);
    }
  }
  mqtt.publishJson(mqtt.topic(slot.key) + "/state", doc, true);
  resetAverages(slot);
  return true;
}

#endif
