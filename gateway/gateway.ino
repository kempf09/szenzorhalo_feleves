// Gateway: ESP32, BLE central <-> Wi-Fi MQTT client.
//
//  - finds sensors by BLE service UUID, name "SZH-S<n>" -> MQTT id "s<n>"
//  - polls each sensor's value + acceleration (pull), forwards alarms (push)
//  - writes the shared alarm limit (from MQTT) to every connected sensor
//  - reports gateway health (LWT + heartbeat) and per-sensor status
//
// See docs/ARCHITECTURE.md, sections 3 and 4.
// Build: ESP32 core 3.x, PubSubClient, Tools -> Partition Scheme -> Huge APP.

#include <Arduino.h>
#include <WiFi.h>
#include <PubSubClient.h>
#include <Preferences.h>
#include <BLEDevice.h>
#include <BLEUtils.h>
#include <BLEScan.h>
#include <BLEClient.h>
#include <BLEAdvertisedDevice.h>

#include "config.h"

#if VIRTUAL_ACCEL_SENSOR && VIRTUAL_ACCEL_ID <= MAX_SENSORS
#error "VIRTUAL_ACCEL_ID collides with a physical sensor id: make it > MAX_SENSORS"
#endif

// ---------- Types ----------
enum SlotState { S_SEARCHING, S_ONLINE };

struct Slot {
  int id;                      // 1..MAX_SENSORS
  SlotState state;
  BLEClient *client;
  BLERemoteCharacteristic *chValue, *chLimit, *chAlarm, *chStatus;
  BLERemoteCharacteristic *chAccel;  // optional (older sensor firmware has none)

  volatile bool disconnected;  // set by BLE disconnect callback
  volatile bool queued;        // a found advertisement is waiting in foundQueue

  unsigned long nextAttempt;   // backoff: don't connect before this
  unsigned long backoff;
  unsigned long lastPoll;
  unsigned long lastStatusPub;
  int failCount;
  uint32_t reconnects;
  bool everConnected;

  bool limitDirty;             // limit must be (re)written to this sensor
  float limitOnSensor;         // read back from the sensor
  bool limitKnown;
  int rssi;
  bool alarm;
  bool sensorOk;
  unsigned long sensorUptime;
  unsigned long sensorErr;
};

struct FoundDevice {           // scan callback -> loop()
  uint8_t idx;
  char addr[18];
  uint8_t addrType;
};

struct AlarmEvent {            // notify callback -> loop()
  uint8_t idx;
  bool alarm;
};

// ---------- Globals ----------
WiFiClient wifiClient;
PubSubClient mqtt(wifiClient);
Preferences prefs;

Slot slots[MAX_SENSORS];
QueueHandle_t foundQueue;
QueueHandle_t alarmQueue;

BLEScan *pBLEScan;
volatile bool scanning = false;

float limitValue = DEFAULT_LIMIT;
char clientId[32];
unsigned long lastMqttAttempt = 0;
unsigned long lastHeartbeat = 0;
bool wifiWasConnected = false;

// ---------- Helpers ----------
bool parseFloatStrict(const String &s, float &out) {
  String t = s;
  t.trim();
  if (t.length() == 0) return false;
  char *end;
  out = strtof(t.c_str(), &end);
  return *end == '\0';
}

String topic(const char *suffix) {
  return String(TOPIC_PREFIX) + "/" + suffix;
}

String sensorTopic(const Slot &s, const char *suffix) {
  return String(TOPIC_PREFIX) + "/sensor/s" + s.id + "/" + suffix;
}

// PubSubClient publishes at QoS 0 only; retained flag is supported.
void publish(const String &t, const String &payload, bool retained) {
  if (mqtt.connected()) mqtt.publish(t.c_str(), payload.c_str(), retained);
}

int onlineCount() {
  int n = 0;
  for (auto &s : slots) if (s.state == S_ONLINE) n++;
  return n;
}

// The virtual accelerometer sensor exists only through physical sensor 1.
bool isVirtualSource(const Slot &s) { return VIRTUAL_ACCEL_SENSOR && s.id == 1; }

String virtualTopic(const char *suffix) {
  return String(TOPIC_PREFIX) + "/sensor/s" + VIRTUAL_ACCEL_ID + "/" + suffix;
}

// ---------- MQTT publishing ----------
void publishSensorStatus(Slot &s, const char *conn) {
  char buf[200];
  if (strcmp(conn, "online") == 0) {
    char lim[16] = "null";
    if (s.limitKnown) snprintf(lim, sizeof(lim), "%.1f", s.limitOnSensor);
    snprintf(buf, sizeof(buf),
             "{\"conn\":\"online\",\"rssi\":%d,\"limit\":%s,\"reconnects\":%lu,"
             "\"sensorOk\":%s,\"sensorUptime\":%lu,\"errCount\":%lu}",
             s.rssi, lim, (unsigned long)s.reconnects,
             s.sensorOk ? "true" : "false", s.sensorUptime, s.sensorErr);
  } else {
    snprintf(buf, sizeof(buf), "{\"conn\":\"%s\",\"reconnects\":%lu}", conn,
             (unsigned long)s.reconnects);
  }
  publish(sensorTopic(s, "status"), buf, true);
  s.lastStatusPub = millis();

  // The virtual accel sensor has the same connection as its physical source.
  if (isVirtualSource(s)) {
    if (strcmp(conn, "online") == 0) {
      snprintf(buf, sizeof(buf),
               "{\"conn\":\"online\",\"virtual\":true,\"source\":\"s1\",\"rssi\":%d,"
               "\"reconnects\":%lu,\"sensorOk\":%s}",
               s.rssi, (unsigned long)s.reconnects, s.sensorOk ? "true" : "false");
    } else {
      snprintf(buf, sizeof(buf),
               "{\"conn\":\"%s\",\"virtual\":true,\"source\":\"s1\",\"reconnects\":%lu}",
               conn, (unsigned long)s.reconnects);
    }
    publish(virtualTopic("status"), buf, true);
  }
}

// accel characteristic: "x;y;z" (m/s^2) -> {"x":..,"y":..,"z":..}
void publishAccel(Slot &s) {
  String raw = s.chAccel->readValue();
  float x, y, z;
  if (sscanf(raw.c_str(), "%f;%f;%f", &x, &y, &z) != 3) return;
  char buf[80];
  snprintf(buf, sizeof(buf), "{\"x\":%.2f,\"y\":%.2f,\"z\":%.2f}", x, y, z);
  // With the virtual sensor on, sensor 1's accel goes out as sensor s2.
  publish(isVirtualSource(s) ? virtualTopic("accel") : sensorTopic(s, "accel"),
          buf, false);
}

void publishAlarm(Slot &s) {
  publish(sensorTopic(s, "alarm"), s.alarm ? "1" : "0", true);
}

void publishHeartbeat() {
  char buf[160];
  snprintf(buf, sizeof(buf),
           "{\"uptime\":%lu,\"wifiRssi\":%d,\"sensors\":%d,\"online\":%d,"
           "\"limit\":%.1f}",
           millis() / 1000, WiFi.RSSI(), MAX_SENSORS + (VIRTUAL_ACCEL_SENSOR ? 1 : 0),
           onlineCount() + ((VIRTUAL_ACCEL_SENSOR && slots[0].state == S_ONLINE) ? 1 : 0),
           limitValue);
  publish(topic("gw/heartbeat"), buf, false);
}

// ---------- MQTT ----------
void onMqttMessage(char *t, byte *payload, unsigned int length) {
  String msg;
  for (unsigned int i = 0; i < length; i++) msg += (char)payload[i];
  Serial.printf("[MQTT] %s = %s\n", t, msg.c_str());

  if (topic("cmd/limit") == t) {
    float v;
    if (!parseFloatStrict(msg, v) || v < LIMIT_MIN || v > LIMIT_MAX) {
      Serial.println("[MQTT] invalid limit ignored");
      return;
    }
    limitValue = v;
    prefs.putFloat("limit", limitValue);
    for (auto &s : slots) s.limitDirty = true;  // written in loop()
    Serial.printf("[LIMIT] new shared limit %.1f\n", limitValue);
  }
}

void mqttConnect() {
  Serial.printf("[MQTT] connecting to %s as %s ... ", MQTT_HOST, clientId);
  String statusTopic = topic("gw/status");
  // Last will: the broker publishes "offline" (retained) if we disappear.
  if (mqtt.connect(clientId, statusTopic.c_str(), 1, true, "offline")) {
    Serial.println("OK");
    publish(statusTopic, "online", true);
    mqtt.subscribe(topic("cmd/limit").c_str(), 1);  // retained -> arrives now
    // Bring Node-RED up to date: everything may have changed while offline.
    for (auto &s : slots) {
      if (s.state == S_ONLINE) {
        publishSensorStatus(s, "online");
        publishAlarm(s);
      } else {
        publishSensorStatus(s, "offline");
      }
    }
#if VIRTUAL_ACCEL_SENSOR
    // The accel sensor has no alarm: clear an old retained alarm on its topic.
    publish(virtualTopic("alarm"), "", true);
#endif
    publishHeartbeat();
    lastHeartbeat = millis();
  } else {
    Serial.printf("failed, rc=%d\n", mqtt.state());
  }
}

// ---------- BLE callbacks (run on the BLE task: only set flags / queue) ----------
class ClientCallbacks : public BLEClientCallbacks {
  int idx;
 public:
  explicit ClientCallbacks(int i) : idx(i) {}
  void onConnect(BLEClient *c) override {}
  void onDisconnect(BLEClient *c) override { slots[idx].disconnected = true; }
};

static void alarmNotifyCb(BLERemoteCharacteristic *ch, uint8_t *data,
                          size_t len, bool isNotify) {
  for (int i = 0; i < MAX_SENSORS; i++) {
    if (slots[i].chAlarm == ch) {
      AlarmEvent e{(uint8_t)i, len > 0 && data[0] == '1'};
      xQueueSend(alarmQueue, &e, 0);
      return;
    }
  }
}

class ScanCallbacks : public BLEAdvertisedDeviceCallbacks {
  void onResult(BLEAdvertisedDevice dev) override {
    if (!dev.haveServiceUUID() ||
        !dev.isAdvertisingService(BLEUUID(SERVICE_UUID)))
      return;
    if (!dev.haveName()) return;  // name may come in a later scan response
    String name = dev.getName();
    if (!name.startsWith(NAME_PREFIX)) return;
    int id = name.substring(strlen(NAME_PREFIX)).toInt();
    if (id < 1 || id > MAX_SENSORS) return;

    Slot &s = slots[id - 1];
    if (s.state != S_SEARCHING || s.queued) return;
    if ((long)(millis() - s.nextAttempt) < 0) return;  // still backing off

    FoundDevice f;
    f.idx = id - 1;
    strncpy(f.addr, dev.getAddress().toString().c_str(), sizeof(f.addr));
    f.addr[sizeof(f.addr) - 1] = '\0';
    f.addrType = (uint8_t)dev.getAddressType();
    if (xQueueSend(foundQueue, &f, 0) == pdTRUE) s.queued = true;
  }
};

static void scanComplete(BLEScanResults results) { scanning = false; }

// ---------- Sensor handling ----------
void writeLimit(Slot &s) {
  char buf[16];
  snprintf(buf, sizeof(buf), "%.1f", limitValue);
  s.chLimit->writeValue((uint8_t *)buf, strlen(buf), true);
  float back;
  s.limitKnown = parseFloatStrict(s.chLimit->readValue(), back);
  if (s.limitKnown) s.limitOnSensor = back;
  s.limitDirty = false;
  Serial.printf("[S%d] limit written %s, sensor reports %.1f\n", s.id, buf,
                s.limitKnown ? s.limitOnSensor : NAN);
}

// status characteristic: "<uptime_s>,<sensor_ok>,<err_count>"
void readSensorStatus(Slot &s) {
  String st = s.chStatus->readValue();
  unsigned long up = 0, err = 0;
  int ok = 0;
  if (sscanf(st.c_str(), "%lu,%d,%lu", &up, &ok, &err) == 3) {
    s.sensorUptime = up;
    s.sensorOk = ok != 0;
    s.sensorErr = err;
  }
  s.rssi = s.client->getRssi();
}

void markLost(Slot &s, const char *why) {
  Serial.printf("[S%d] lost (%s)\n", s.id, why);
  s.state = S_SEARCHING;
  s.chValue = s.chLimit = s.chAlarm = s.chStatus = s.chAccel = nullptr;
  s.nextAttempt = millis() + s.backoff;
  publishSensorStatus(s, "offline");
  // The client object is deleted right before the next connect attempt.
}

void connectFailed(Slot &s, const char *why) {
  Serial.printf("[S%d] connect failed: %s (retry in %lu ms)\n", s.id, why,
                s.backoff);
  if (s.client && s.client->isConnected()) s.client->disconnect();
  s.chValue = s.chLimit = s.chAlarm = s.chStatus = s.chAccel = nullptr;
  s.nextAttempt = millis() + s.backoff;
  s.backoff = min(s.backoff * 2, (unsigned long)BACKOFF_MAX_MS);
  publishSensorStatus(s, "offline");
}

// Blocks for ~1-2 s (connect + service discovery). Acceptable: well below
// the MQTT keep-alive.
void connectSlot(Slot &s, const FoundDevice &f) {
  if (scanning) {
    pBLEScan->stop();  // don't connect while scanning
    scanning = false;
  }
  Serial.printf("[S%d] connecting to %s\n", s.id, f.addr);
  publishSensorStatus(s, "connecting");
  mqtt.loop();

  if (s.client) {
    delete s.client;
    s.client = nullptr;
  }
  s.client = BLEDevice::createClient();
  s.client->setClientCallbacks(new ClientCallbacks(s.id - 1));
  s.disconnected = false;

  if (!s.client->connect(BLEAddress(f.addr), (esp_ble_addr_type_t)f.addrType)) {
    connectFailed(s, "connect");
    return;
  }

  BLERemoteService *svc = s.client->getService(SERVICE_UUID);
  if (!svc) { connectFailed(s, "service not found"); return; }
  s.chValue = svc->getCharacteristic(CHAR_VALUE_UUID);
  s.chLimit = svc->getCharacteristic(CHAR_LIMIT_UUID);
  s.chAlarm = svc->getCharacteristic(CHAR_ALARM_UUID);
  s.chStatus = svc->getCharacteristic(CHAR_STATUS_UUID);
  s.chAccel = svc->getCharacteristic(CHAR_ACCEL_UUID);  // may be nullptr
  if (!s.chValue || !s.chLimit || !s.chAlarm || !s.chStatus) {
    connectFailed(s, "characteristic missing");
    return;
  }
  if (!s.chAlarm->canNotify()) { connectFailed(s, "alarm has no notify"); return; }

  // SYNC: limit first, then current alarm state, then subscribe to changes.
  writeLimit(s);
  s.alarm = s.chAlarm->readValue() == "1";
  s.chAlarm->registerForNotify(alarmNotifyCb);
  readSensorStatus(s);

  if (s.everConnected) s.reconnects++;
  s.everConnected = true;
  s.state = S_ONLINE;
  s.failCount = 0;
  s.backoff = BACKOFF_MIN_MS;
  s.lastPoll = 0;
  Serial.printf("[S%d] online, alarm=%d, rssi=%d\n", s.id, s.alarm, s.rssi);
  publishSensorStatus(s, "online");
  publishAlarm(s);
}

void serviceSlot(Slot &s, unsigned long now) {
  if (s.disconnected || !s.client->isConnected()) {
    markLost(s, "disconnected");
    return;
  }

  if (s.limitDirty) {
    writeLimit(s);
    publishSensorStatus(s, "online");
  }

  if (now - s.lastPoll >= POLL_MS) {
    s.lastPoll = now;
    float v;
    if (parseFloatStrict(s.chValue->readValue(), v)) {
      s.failCount = 0;
      publish(sensorTopic(s, "value"), String(v, 2), false);
      if (s.chAccel) publishAccel(s);
    } else if (++s.failCount >= MAX_READ_FAILS) {
      s.client->disconnect();
      markLost(s, "read failures");
      return;
    }
  }

  if (now - s.lastStatusPub >= STATUS_MS) {
    readSensorStatus(s);
    publishSensorStatus(s, "online");
  }
}

// ---------- Setup ----------
void setup() {
  Serial.begin(115200);
  delay(200);
  Serial.println("\n=== SZH gateway ===");

  prefs.begin("szhgw", false);
  limitValue = prefs.getFloat("limit", DEFAULT_LIMIT);

  for (int i = 0; i < MAX_SENSORS; i++) {
    Slot &s = slots[i];  // globals are zero-initialised
    s.id = i + 1;
    s.state = S_SEARCHING;
    s.backoff = BACKOFF_MIN_MS;
    s.nextAttempt = 0;
  }
  foundQueue = xQueueCreate(MAX_SENSORS * 2, sizeof(FoundDevice));
  alarmQueue = xQueueCreate(16, sizeof(AlarmEvent));

  // Unique MQTT client id from the chip MAC.
  uint64_t mac = ESP.getEfuseMac();
  snprintf(clientId, sizeof(clientId), "szh-gw-%04X%08X",
           (uint16_t)(mac >> 32), (uint32_t)mac);

  // Wi-Fi: non-blocking, the driver reconnects by itself.
  // (Modem sleep must stay enabled while BLE is running: don't setSleep(false).)
  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(true);
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);

  mqtt.setServer(MQTT_HOST, MQTT_PORT);
  mqtt.setCallback(onMqttMessage);
  mqtt.setKeepAlive(MQTT_KEEPALIVE_S);
  mqtt.setSocketTimeout(5);
  mqtt.setBufferSize(512);

  BLEDevice::init("SZH-GW");
  pBLEScan = BLEDevice::getScan();
  // wantDuplicates = true: the sensor name can arrive in a later scan response
  pBLEScan->setAdvertisedDeviceCallbacks(new ScanCallbacks(), true);
  pBLEScan->setActiveScan(true);
  pBLEScan->setInterval(100);
  pBLEScan->setWindow(50);  // leave radio time for Wi-Fi
}

// ---------- Loop ----------
void loop() {
  unsigned long now = millis();

  // Wi-Fi + MQTT
  bool wifiUp = WiFi.status() == WL_CONNECTED;
  if (wifiUp != wifiWasConnected) {
    wifiWasConnected = wifiUp;
    if (wifiUp) Serial.printf("[WiFi] connected, IP %s\n", WiFi.localIP().toString().c_str());
    else Serial.println("[WiFi] disconnected");
  }
  if (wifiUp) {
    if (!mqtt.connected() && now - lastMqttAttempt >= MQTT_RETRY_MS) {
      lastMqttAttempt = now;
      mqttConnect();
    }
    mqtt.loop();
  }

  // Alarm notifications from sensors (push)
  AlarmEvent e;
  while (xQueueReceive(alarmQueue, &e, 0) == pdTRUE) {
    Slot &s = slots[e.idx];
    s.alarm = e.alarm;
    Serial.printf("[S%d] ALARM %s\n", s.id, s.alarm ? "ON" : "cleared");
    publishAlarm(s);
  }

  // Newly found sensors
  FoundDevice f;
  while (xQueueReceive(foundQueue, &f, 0) == pdTRUE) {
    Slot &s = slots[f.idx];
    s.queued = false;
    if (s.state == S_SEARCHING) connectSlot(s, f);
  }

  // Connected sensors: poll value, write limit, status
  for (auto &s : slots) {
    if (s.state == S_ONLINE) serviceSlot(s, millis());
  }

  // Scan only while some sensor is missing
  bool missing = onlineCount() < MAX_SENSORS;
  if (missing && !scanning) {
    pBLEScan->clearResults();
    scanning = pBLEScan->start(SCAN_SECONDS, scanComplete, false);
  }

  // Heartbeat
  if (mqtt.connected() && now - lastHeartbeat >= HEARTBEAT_MS) {
    lastHeartbeat = now;
    publishHeartbeat();
  }

  delay(10);
}
