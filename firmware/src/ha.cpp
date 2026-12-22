#include "ha.h"

#include <ArduinoJson.h>
#include <ESPmDNS.h>
#include <PubSubClient.h>
#include <WiFi.h>
#include <esp_mac.h>

#include "board.h"
#include "log.h"
#include "schedule.h"
#include "version.h"

namespace ha {

static Settings *cfg = nullptr;
static webui::Status *status = nullptr;
static NetworkClient net;
static PubSubClient mqtt(net);

static String base, devId;          // "fotolijst/<hostname>", "fotolijst_<mac>"
static uint32_t lastAttempt = 0;
static bool attempted = false, everConnected = false;
static uint32_t connectedAt = 0;
static String lastState;            // laatst verstuurde status-JSON
static uint32_t lastStateCheck = 0;
static uint32_t photoSent = 0;      // versie van de laatst verstuurde foto
static int lastError = 0;

static constexpr uint32_t RETRY_MS = 30000;
static constexpr const char *FIT_OPTIONS[] = {"bijsnijden", "hele foto"};
static constexpr const char *SCHED_OPTIONS[] = {"na een vaste tijd", "op vaste tijden"};

// ------------------------------------------------------------------ versturen

// PUBLISH (QoS 0) zelf opbouwen en rechtstreeks over de verbinding sturen: PubSubClient's
// beginPublish rekent de lengte in 16 bits uit en kan dus niets groter dan 64 KB versturen.
static bool publishBig(const String &topic, const uint8_t *data, size_t len, bool retain) {
  if (!mqtt.connected()) return false;
  uint8_t head[5 + 2];
  size_t h = 0;
  head[h++] = 0x30 | (retain ? 1 : 0);
  size_t remaining = 2 + topic.length() + len;
  do {   // "variable byte integer": 7 bits per byte, hoogste bit = er volgt nog een byte
    uint8_t b = remaining % 128;
    remaining /= 128;
    head[h++] = remaining ? b | 0x80 : b;
  } while (remaining);
  head[h++] = topic.length() >> 8;
  head[h++] = topic.length() & 0xFF;

  auto send = [&](const uint8_t *p, size_t n) {
    uint32_t lastProgress = millis();
    for (size_t off = 0; off < n;) {
      size_t k = net.write(p + off, std::min<size_t>(4096, n - off));
      if (k > 0) {
        off += k;
        lastProgress = millis();
      } else if (!net.connected() || millis() - lastProgress > 10000) {
        logf("ERR MQTT: versturen gestopt na %u van %u bytes\n", (unsigned)off, (unsigned)n);
        return false;
      } else {
        delay(5);
      }
    }
    return true;
  };
  return send(head, h) && send((const uint8_t *)topic.c_str(), topic.length()) && send(data, len);
}

static bool publishString(const String &topic, const String &s, bool retain) {
  return publishBig(topic, (const uint8_t *)s.c_str(), s.length(), retain);
}

static String refreshLabel(uint32_t s) {
  for (int i = 0; i < REFRESH_N; i++)
    if (REFRESH_OPTIONS[i] == s) return REFRESH_LABELS[i];
  return "elke " + String(s) + " s";
}

// Eén discovery-bericht voor het hele apparaat (homeassistant/device/<id>/config).
static void publishDiscovery() {
  JsonDocument d;
  JsonObject dev = d["dev"].to<JsonObject>();
  dev["ids"][0] = devId;
  dev["name"] = cfg->hostname;   // de naam op het netwerk, zodat meerdere lijsten uit elkaar te houden zijn
  dev["mf"] = "epaper-immich-frame";
  dev["mdl"] = BOARD_NAME;
  dev["sw"] = FW_VERSION;
  dev["cu"] = "http://" + WiFi.localIP().toString() + "/";
  d["o"]["name"] = "epaper-immich-frame";
  d["o"]["url"] = "https://github.com/sebastius/epaper-immich-frame";
  if (!cfg->lowPower) d["avty_t"] = base + "/status";   // zuinig: laatste waarden laten staan
  const String state = base + "/state";
  JsonObject c = d["cmps"].to<JsonObject>();

  auto comp = [&](const char *key, const char *platform, const char *name) {
    JsonObject o = c[key].to<JsonObject>();
    o["p"] = platform;
    o["name"] = name;
    o["uniq_id"] = devId + "_" + key;
    return o;
  };
  auto button = [&](const char *key, const char *name, const char *icon) {
    JsonObject o = comp(key, "button", name);
    o["cmd_t"] = base + "/cmd/" + key;
    o["ic"] = icon;
    o["ret"] = true;   // zuinige stand: blijft bij de broker liggen tot de lijst wakker wordt
  };
  auto sensor = [&](const char *key, const char *name, const char *icon) {
    JsonObject o = comp(key, "sensor", name);
    o["stat_t"] = state;
    o["val_tpl"] = String("{{ value_json.") + key + " }}";
    if (icon) o["ic"] = icon;
    return o;
  };
  auto setting = [&](const char *key, const char *platform, const char *name) {
    JsonObject o = comp(key, platform, name);
    o["stat_t"] = state;
    o["val_tpl"] = String("{{ value_json.") + key + " }}";
    o["cmd_t"] = base + "/set/" + key;
    o["ent_cat"] = "config";
    o["ret"] = true;
    return o;
  };
  auto number = [&](const char *key, const char *name, float min, float max, float step) {
    JsonObject o = setting(key, "number", name);
    o["min"] = min;
    o["max"] = max;
    o["step"] = step;
    o["mode"] = "box";
  };

  button("new", "Nieuwe foto", "mdi:image-refresh");
  button("prev", "Vorige foto", "mdi:image-move");
  button("never", "Nooit meer tonen", "mdi:image-remove");
  {
    JsonObject o = comp("update", "update", "Firmware");
    o["stat_t"] = state;
    o["val_tpl"] = "{{ value_json.fw | tojson }}";
    o["cmd_t"] = base + "/cmd/update";
    o["pl_inst"] = "install";
    o["ent_cat"] = "diagnostic";
    o["dev_cla"] = "firmware";
    o = comp("check", "button", "Updates zoeken");
    o["cmd_t"] = base + "/cmd/check";
    o["ent_cat"] = "diagnostic";
    o["ret"] = true;
  }
  sensor("photo", "Foto", "mdi:image");
  sensor("result", "Laatste resultaat", "mdi:information-outline");
  sensor("activity", "Bezig met", "mdi:progress-clock");
  sensor("next", "Volgende foto", "mdi:clock-outline");
  if (HAS_BATTERY) {
    JsonObject o = sensor("battery", "Accuspanning", nullptr);
    o["dev_cla"] = "voltage";
    o["unit_of_meas"] = "V";
    o["stat_cla"] = "measurement";
    o["ent_cat"] = "diagnostic";
    o = sensor("batpct", "Accu", nullptr);
    o["dev_cla"] = "battery";
    o["unit_of_meas"] = "%";
    o["stat_cla"] = "measurement";
  }
  {
    JsonObject o = sensor("rssi", "Wifi-signaal", nullptr);
    o["dev_cla"] = "signal_strength";
    o["unit_of_meas"] = "dBm";
    o["ent_cat"] = "diagnostic";
    o = sensor("ip", "IP-adres", "mdi:ip-network");
    o["ent_cat"] = "diagnostic";
  }
  {
    JsonObject o = comp("image", "image", "Op het scherm");
    o["image_topic"] = base + "/photo";
    o["content_type"] = "image/jpeg";
  }
  number("sat", "Verzadiging", 0, 3, 0.05f);
  number("con", "Contrast", 0, 3, 0.05f);
  number("bri", "Helderheid", 0, 3, 0.05f);
  number("warm", "Warmte", 0, 0.3f, 0.01f);
  {
    JsonObject o = setting("rot", "select", "Stand");
    for (int r : {0, 90, 180, 270}) o["options"].add(rotationName(r));
    o = setting("fit", "select", "Foto's die niet passen");
    for (const char *f : FIT_OPTIONS) o["options"].add(f);
    o = setting("refresh", "select", "Nieuwe foto");
    for (int i = 0; i < REFRESH_N; i++) o["options"].add(REFRESH_LABELS[i]);
    o = setting("match", "switch", "Liefst dezelfde stand");
    o = setting("source", "select", "Foto's uit");
    for (int i = 0; i < SOURCE_N; i++) o["options"].add(SOURCE_LABELS[i]);
    o = setting("caption", "select", "Onderschrift");
    for (int i = 0; i < CAPTION_N; i++) o["options"].add(CAPTION_LABELS[i]);
    o = setting("ota", "select", "Updates");
    for (int i = 0; i < OTA_N; i++) o["options"].add(OTA_LABELS[i]);
    o = setting("sched", "select", "Rooster");
    for (const char *m : SCHED_OPTIONS) o["options"].add(m);
    setting("faces", "switch", "Gezichten in beeld");
    setting("quiet", "switch", "Rusttijd");
    setting("clean", "switch", "Dagelijks wit verversen");
    if (HAS_BATTERY) setting("lowbat", "switch", "Accumelding op het scherm");
    o = setting("hold", "switch", "Foto vasthouden");
    o.remove("ent_cat");   // geen instelling maar bediening
    o["ic"] = "mdi:pin";
    static const char *const texts[][2] = {{"times", "Vaste tijden"}, {"quietfrom", "Rusttijd van"},
                                           {"quietto", "Rusttijd tot"}, {"album", "Album(s)"}, {"people", "Personen"}};
    for (auto &t : texts) setting(t[0], "text", t[1])["max"] = 255;
  }

  String out;
  serializeJson(d, out);
  if (!publishString("homeassistant/device/" + devId + "/config", out, true))
    logf("ERR MQTT: discovery versturen mislukt (%u bytes)\n", (unsigned)out.length());
}

// Status-JSON; alleen aanroepen met de lock vast.
static String stateJson() {
  JsonDocument d;
  String photo = status->photoName;
  if (status->photoDate.length()) photo += (photo.length() ? ", " : "") + status->photoDate;
  d["photo"] = photo.length() ? photo : (status->photoId.length() ? status->photoId : "-");
  d["result"] = status->lastResult;
  d["activity"] = status->activity.length() ? status->activity : "niets";
  if (HAS_BATTERY && status->batteryVolts > 0) d["battery"] = serialized(String(status->batteryVolts, 2));
  d["rssi"] = WiFi.RSSI();
  d["ip"] = WiFi.localIP().toString();
  d["sat"] = serialized(String(cfg->saturation, 2));
  d["con"] = serialized(String(cfg->contrast, 2));
  d["bri"] = serialized(String(cfg->brightness, 2));
  d["warm"] = serialized(String(cfg->warmth, 2));
  d["rot"] = rotationName(cfg->rotation);
  d["fit"] = FIT_OPTIONS[cfg->contain ? 1 : 0];
  d["refresh"] = refreshLabel(cfg->refreshSeconds);
  d["match"] = cfg->onlyMatching ? "ON" : "OFF";
  d["source"] = SOURCE_LABELS[cfg->source];
  d["caption"] = CAPTION_LABELS[cfg->caption];
  d["ota"] = OTA_LABELS[cfg->otaMode];
  d["sched"] = SCHED_OPTIONS[cfg->scheduleMode ? 1 : 0];
  auto onOff = [](bool b) { return b ? "ON" : "OFF"; };
  d["faces"] = onOff(cfg->faces);
  d["quiet"] = onOff(cfg->quietOn);
  d["clean"] = onOff(cfg->cleanDaily);
  d["lowbat"] = onOff(cfg->lowBatWarn);
  d["hold"] = onOff(cfg->hold);
  d["times"] = cfg->fixedTimes;
  d["quietfrom"] = schedule::minutesText(cfg->quietFrom);
  d["quietto"] = schedule::minutesText(cfg->quietTo);
  d["album"] = cfg->immichAlbum;
  d["people"] = cfg->people;
  d["next"] = status->held ? String("vastgehouden") : status->nextAt ? schedule::timeText(status->nextAt) : String("onbekend");
  if (HAS_BATTERY && status->batteryPercent >= 0) d["batpct"] = status->batteryPercent;
  JsonObject fw = d["fw"].to<JsonObject>();
  fw["installed_version"] = FW_VERSION;
  fw["latest_version"] = status->updateLatest.length() ? status->updateLatest : String(FW_VERSION);
  fw["title"] = "epaper-immich-frame";
  if (status->updatePage.length()) fw["release_url"] = status->updatePage;
  if (status->updateState.startsWith("installeren: ")) {
    fw["in_progress"] = true;
    fw["update_percentage"] = status->updateState.substring(13).toInt();
  }
  String out;
  serializeJson(d, out);
  return out;
}

// ------------------------------------------------------------------ ontvangen

static void onMessage(char *topicC, uint8_t *payload, unsigned int len) {
  const String topic = topicC;
  const String value = String((const char *)payload, len);   // kopie: de buffer wordt hergebruikt
  if (value.isEmpty()) return;                                // ons eigen "wissen", zie onder
  // Bewaarde opdracht meteen wissen, anders voert de lijst hem bij elke start opnieuw uit.
  mqtt.publish(topic.c_str(), "", true);

  const String cmd = base + "/cmd/", set = base + "/set/";
  if (topic.startsWith(cmd)) {
    const String what = topic.substring(cmd.length());
    logf("MQTT: opdracht %s\n", what.c_str());
    if (what == "new") webui::requestFetch(false);
    else if (what == "prev") webui::requestFetch(true);
    else if (what == "never") webui::requestAction(webui::NEVER_SHOW);
    else if (what == "check") webui::requestAction(webui::OTA_CHECK);
    else if (what == "update" && value == "install") webui::requestAction(webui::OTA_INSTALL);
    return;
  }
  if (!topic.startsWith(set)) return;
  const String key = topic.substring(set.length());
  webui::lock();
  Settings s = *cfg;
  bool ok = true;
  if (key == "sat") s.saturation = constrain(value.toFloat(), 0.0f, 3.0f);
  else if (key == "con") s.contrast = constrain(value.toFloat(), 0.0f, 3.0f);
  else if (key == "bri") s.brightness = constrain(value.toFloat(), 0.0f, 3.0f);
  else if (key == "warm") s.warmth = constrain(value.toFloat(), 0.0f, 0.3f);
  else if (key == "match") s.onlyMatching = value == "ON";
  else if (key == "fit") s.contain = value == FIT_OPTIONS[1];
  else if (key == "rot") {
    ok = false;
    for (int r : {0, 90, 180, 270})
      if (value == rotationName(r)) s.rotation = r, ok = true;
  } else if (key == "refresh") {
    ok = false;
    for (int i = 0; i < REFRESH_N; i++)
      if (value == REFRESH_LABELS[i]) s.refreshSeconds = REFRESH_OPTIONS[i], ok = true;
  } else if (key == "source" || key == "caption" || key == "ota" || key == "sched") {
    const char *const *labels = key == "source" ? SOURCE_LABELS : key == "caption" ? CAPTION_LABELS
                               : key == "ota"   ? OTA_LABELS    : SCHED_OPTIONS;
    const int n = key == "source" ? SOURCE_N : key == "caption" ? CAPTION_N : key == "ota" ? OTA_N : 2;
    ok = false;
    for (int i = 0; i < n; i++) {
      if (value != labels[i]) continue;
      ok = true;
      if (key == "source") s.source = i;
      else if (key == "caption") s.caption = i;
      else if (key == "ota") s.otaMode = i;
      else s.scheduleMode = i;
    }
  } else if (key == "faces") s.faces = value == "ON";
  else if (key == "quiet") s.quietOn = value == "ON";
  else if (key == "clean") s.cleanDaily = value == "ON";
  else if (key == "lowbat") s.lowBatWarn = value == "ON";
  else if (key == "hold") s.hold = value == "ON";
  else if (key == "album") s.immichAlbum = value, ok = value.length() > 0;
  else if (key == "people") s.people = value;
  else if (key == "times" || key == "quietfrom" || key == "quietto") {
    int m[12], n = 0;
    ok = schedule::parseTimes(value, m, key == "times" ? 12 : 1, n) && n > 0;
    if (ok && key == "times") s.fixedTimes = value;
    else if (ok && key == "quietfrom") s.quietFrom = m[0];
    else if (ok) s.quietTo = m[0];
  } else {
    ok = false;
  }
  if (ok) {
    logf("MQTT: %s = %s\n", key.c_str(), value.c_str());
    webui::submitSettings(s, "MQTT");
  } else {
    logf("MQTT: onbekende instelling %s = %s\n", key.c_str(), value.c_str());
  }
  webui::unlock();
  lastState = "";   // status opnieuw sturen, ook als er niets veranderde (HA wacht erop)
}

// ------------------------------------------------------------------ verbinding

static void connect() {
  attempted = true;
  lastAttempt = millis();
  // ".local"-namen bestaan alleen via mDNS; gewone DNS kent ze niet.
  if (cfg->mqttHost.endsWith(".local")) {
    static bool mdnsOn = false;
    if (!mdnsOn) mdnsOn = MDNS.begin(cfg->hostname.c_str());
    const String name = cfg->mqttHost.substring(0, cfg->mqttHost.length() - 6);
    IPAddress ip = MDNS.queryHost(name.c_str(), 3000);
    if (ip == IPAddress()) {
      if (lastError != -100) logf("ERR MQTT: %s niet gevonden via mDNS\n", cfg->mqttHost.c_str());
      lastError = -100;
      return;
    }
    mqtt.setServer(ip, cfg->mqttPort);
  } else {
    static String host;   // PubSubClient bewaart alleen de pointer: eigen kopie houden
    host = cfg->mqttHost;
    mqtt.setServer(host.c_str(), cfg->mqttPort);
  }
  const String clientId = devId;
  const String will = base + "/status";
  bool ok = cfg->lowPower
                ? mqtt.connect(clientId.c_str(), cfg->mqttUser.c_str(), cfg->mqttPass.c_str())
                : mqtt.connect(clientId.c_str(), cfg->mqttUser.c_str(), cfg->mqttPass.c_str(), will.c_str(), 1,
                               true, "offline");
  if (!ok) {
    if (mqtt.state() != lastError)
      logf("ERR MQTT: geen verbinding met %s:%u (status %d)\n", cfg->mqttHost.c_str(), cfg->mqttPort,
           mqtt.state());
    lastError = mqtt.state();
    return;
  }
  lastError = 0;
  logf("MQTT verbonden met %s:%u, onderwerp %s\n", cfg->mqttHost.c_str(), cfg->mqttPort, base.c_str());
  everConnected = true;
  connectedAt = millis();
  publishDiscovery();
  if (!cfg->lowPower) mqtt.publish(will.c_str(), "online", true);
  mqtt.subscribe((base + "/cmd/+").c_str());
  mqtt.subscribe((base + "/set/+").c_str());
  lastState = "";
  photoSent = 0;
}

void begin(Settings *settings, webui::Status *st) {
  cfg = settings;
  status = st;
  uint8_t m[6];
  esp_read_mac(m, ESP_MAC_WIFI_STA);   // werkt ook als de wifi nog niet draait
  char mac[13];
  snprintf(mac, sizeof mac, "%02X%02X%02X%02X%02X%02X", m[0], m[1], m[2], m[3], m[4], m[5]);
  devId = String("fotolijst_") + mac;
  base = "fotolijst/" + cfg->hostname;
  mqtt.setCallback(onMessage);
  mqtt.setBufferSize(1024);
  mqtt.setKeepAlive(60);
  mqtt.setSocketTimeout(5);
}

void loop() {
  if (!cfg || cfg->mqttHost.isEmpty() || WiFi.status() != WL_CONNECTED) return;
  if (!mqtt.connected()) {
    if (!attempted || millis() - lastAttempt >= RETRY_MS) connect();
    return;
  }
  mqtt.loop();

  if (millis() - lastStateCheck >= 500) {
    lastStateCheck = millis();
    webui::lock();
    String s = stateJson();
    size_t len;
    uint32_t version;
    const uint8_t *jpeg = webui::photoForPublish(len, version);
    if (jpeg && version != photoSent) {
      // Onder de lock: de hoofdtaak mag de foto intussen niet vrijgeven.
      if (publishBig(base + "/photo", jpeg, len, true)) photoSent = version;
      else logf("ERR MQTT: foto versturen mislukt\n");
    }
    webui::unlock();
    if (s != lastState && publishString(base + "/state", s, true)) lastState = s;
  }
}

String statusText() {
  if (!cfg || cfg->mqttHost.isEmpty()) return "uit";
  if (mqtt.connected()) return "verbonden met " + cfg->mqttHost;
  if (!attempted) return "nog niet verbonden";
  switch (lastError) {
    case MQTT_CONNECT_BAD_CREDENTIALS:
    case MQTT_CONNECT_UNAUTHORIZED: return "gebruiker of wachtwoord geweigerd";
    case MQTT_CONNECTION_TIMEOUT:
    case MQTT_CONNECT_FAILED: return "broker niet bereikbaar";
    case -100: return cfg->mqttHost + " niet gevonden (probeer het IP-adres)";
    default: return "geen verbinding (status " + String(lastError) + ")";
  }
}

bool settled() {
  if (!cfg || cfg->mqttHost.isEmpty() || WiFi.status() != WL_CONNECTED) return true;
  if (!mqtt.connected()) return attempted;   // geprobeerd en mislukt: niet blijven wachten
  if (millis() - connectedAt < 2000) return false;   // tijd om bewaarde opdrachten te ontvangen
  size_t len;
  uint32_t version;
  webui::lock();
  const uint8_t *jpeg = webui::photoForPublish(len, version);
  const bool photoDone = !jpeg || version == photoSent;
  const bool stateDone = lastState.length() && lastState == stateJson();
  webui::unlock();
  return photoDone && stateDone;
}

}  // namespace ha
