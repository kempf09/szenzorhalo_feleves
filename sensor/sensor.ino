// Sensor node: ESP32 + MPU6050 gyroscope, BLE GATT server.
//
// Characteristics (all ASCII text, readable with LightBlue / BLE Scanner):
//   value  (READ)          current angular rate magnitude, deg/s, e.g. "37.42"
//   limit  (READ, WRITE)   alarm limit, deg/s, e.g. "100.0" (stored in NVS)
//   alarm  (READ, NOTIFY)  "1" = alarm, "0" = cleared; notified on change
//   status (READ)          "<uptime_s>,<sensor_ok>,<err_count>"
//   accel  (READ)          acceleration x;y;z in m/s^2, e.g. "0.12;-0.05;9.81"
//
// See docs/ARCHITECTURE.md, section 2.

#include <Arduino.h>
#include <Wire.h>
#include <Adafruit_MPU6050.h>
#include <Adafruit_Sensor.h>
#include <BLEDevice.h>
#include <BLEUtils.h>
#include <BLEServer.h>
#include <BLE2902.h>
#include <Preferences.h>

#include "config.h"

// ---------- Globals ----------
Adafruit_MPU6050 mpu;
Preferences prefs;

BLEServer *pServer;
BLECharacteristic *chValue;
BLECharacteristic *chLimit;
BLECharacteristic *chAlarm;
BLECharacteristic *chStatus;
BLECharacteristic *chAccel;

volatile bool clientConnected = false;
volatile bool limitChanged = false;   // set in BLE callback, handled in loop()
volatile float pendingLimit = DEFAULT_LIMIT;

float limitValue = DEFAULT_LIMIT;
bool alarmActive = false;

bool sensorOk = false;
uint32_t errCount = 0;
unsigned long lastSample = 0;
unsigned long lastMpuRetry = 0;

float samples[AVG_SAMPLES];
int sampleIdx = 0;
int sampleCount = 0;
float currentValue = 0.0f;
float accX = 0.0f, accY = 0.0f, accZ = 0.0f;  // m/s^2, latest sample

// ---------- Helpers ----------
void setText(BLECharacteristic *ch, const char *text) {
  ch->setValue((uint8_t *)text, strlen(text));
}

void setFloat(BLECharacteristic *ch, float v, int decimals) {
  char buf[16];
  snprintf(buf, sizeof(buf), "%.*f", decimals, v);
  setText(ch, buf);
}

// Parses "123.4" style text. Returns false for empty / non-numeric input.
bool parseFloatStrict(const String &s, float &out) {
  String t = s;
  t.trim();
  if (t.length() == 0) return false;
  char *end;
  out = strtof(t.c_str(), &end);
  return *end == '\0';
}

// ---------- BLE callbacks ----------
// These run on the BLE stack's task: keep them short, no heavy work.
class ServerCallbacks : public BLEServerCallbacks {
  void onConnect(BLEServer *s) override {
    clientConnected = true;
    Serial.println("[BLE] central connected");
  }
  void onDisconnect(BLEServer *s) override {
    clientConnected = false;
    Serial.println("[BLE] central disconnected, advertising again");
    BLEDevice::startAdvertising();  // otherwise the sensor is unreachable
  }
};

class LimitCallbacks : public BLECharacteristicCallbacks {
  void onWrite(BLECharacteristic *ch) override {
    String raw = ch->getValue();
    float v;
    if (parseFloatStrict(raw, v) && v >= LIMIT_MIN && v <= LIMIT_MAX) {
      pendingLimit = v;
      limitChanged = true;
    } else {
      Serial.print("[BLE] invalid limit ignored: '");
      Serial.print(raw);
      Serial.println("'");
      setFloat(chLimit, limitValue, 1);  // restore the valid value
    }
  }
};

// ---------- MPU6050 ----------
bool initMpu() {
  if (!mpu.begin()) {
    Serial.println("[MPU] MPU6050 not found");
    return false;
  }
  mpu.setAccelerometerRange(MPU6050_RANGE_8_G);
  mpu.setGyroRange(MPU6050_RANGE_500_DEG);
  mpu.setFilterBandwidth(MPU6050_BAND_5_HZ);
  Serial.println("[MPU] MPU6050 ready");
  return true;
}

// Reads the MPU6050: returns the angular rate magnitude in deg/s and
// stores the acceleration (m/s^2) in accX / accY / accZ.
bool readMpu(float &magDeg) {
  sensors_event_t a, g, temp;
  if (!mpu.getEvent(&a, &g, &temp)) return false;
  accX = a.acceleration.x;
  accY = a.acceleration.y;
  accZ = a.acceleration.z;
  const float RAD2DEG = 57.29578f;
  float gx = g.gyro.x * RAD2DEG;
  float gy = g.gyro.y * RAD2DEG;
  float gz = g.gyro.z * RAD2DEG;
  magDeg = sqrtf(gx * gx + gy * gy + gz * gz);
  return true;
}

// ---------- Alarm logic (with hysteresis) ----------
void evaluateAlarm() {
  bool newState = alarmActive;
  if (!alarmActive && currentValue > limitValue) {
    newState = true;
  } else if (alarmActive && currentValue < limitValue - HYSTERESIS) {
    newState = false;  // acknowledgement: back below the limit
  }

  if (newState != alarmActive) {
    alarmActive = newState;
    digitalWrite(LED_PIN, alarmActive ? HIGH : LOW);
    setText(chAlarm, alarmActive ? "1" : "0");
    if (clientConnected) chAlarm->notify();  // push to the gateway
    Serial.printf("[ALARM] %s (value %.2f, limit %.1f)\n",
                  alarmActive ? "ON" : "cleared", currentValue, limitValue);
  }
}

void applyNewLimit(float v) {
  limitValue = v;
  prefs.putFloat("limit", limitValue);
  setFloat(chLimit, limitValue, 1);
  Serial.printf("[LIMIT] new limit %.1f deg/s\n", limitValue);
  evaluateAlarm();  // a new limit can trigger / clear the alarm right away
}

void updateStatus() {
  char buf[48];
  snprintf(buf, sizeof(buf), "%lu,%d,%lu",
           (unsigned long)(millis() / 1000), sensorOk ? 1 : 0,
           (unsigned long)errCount);
  setText(chStatus, buf);
}

// ---------- Setup ----------
void setupBle() {
  char name[16];
  snprintf(name, sizeof(name), "SZH-S%d", SENSOR_ID);

  BLEDevice::init(name);
  pServer = BLEDevice::createServer();
  pServer->setCallbacks(new ServerCallbacks());

  BLEService *svc = pServer->createService(SERVICE_UUID);

  chValue = svc->createCharacteristic(CHAR_VALUE_UUID,
                                      BLECharacteristic::PROPERTY_READ);
  chLimit = svc->createCharacteristic(
      CHAR_LIMIT_UUID,
      BLECharacteristic::PROPERTY_READ | BLECharacteristic::PROPERTY_WRITE);
  chAlarm = svc->createCharacteristic(
      CHAR_ALARM_UUID,
      BLECharacteristic::PROPERTY_READ | BLECharacteristic::PROPERTY_NOTIFY);
  chAlarm->addDescriptor(new BLE2902());  // lets the gateway enable notify
  chStatus = svc->createCharacteristic(CHAR_STATUS_UUID,
                                       BLECharacteristic::PROPERTY_READ);
  chAccel = svc->createCharacteristic(CHAR_ACCEL_UUID,
                                      BLECharacteristic::PROPERTY_READ);

  chLimit->setCallbacks(new LimitCallbacks());

  setFloat(chValue, 0.0f, 2);
  setFloat(chLimit, limitValue, 1);
  setText(chAlarm, "0");
  setText(chAccel, "0.00;0.00;0.00");
  updateStatus();

  svc->start();

  BLEAdvertising *adv = BLEDevice::getAdvertising();
  adv->addServiceUUID(SERVICE_UUID);  // the gateway finds sensors by this
  adv->setScanResponse(true);
  adv->setMinPreferred(0x06);
  adv->setMaxPreferred(0x12);
  BLEDevice::startAdvertising();

  Serial.printf("[BLE] advertising as %s\n", name);
}

void setup() {
  Serial.begin(115200);
  pinMode(LED_PIN, OUTPUT);
  digitalWrite(LED_PIN, LOW);

  prefs.begin("szh", false);
  limitValue = prefs.getFloat("limit", DEFAULT_LIMIT);

  // SDA = GPIO21, SCL = GPIO22
  Wire.begin();
  Wire.setClock(400000);
  sensorOk = initMpu();
  if (!sensorOk) errCount++;
  lastMpuRetry = millis();

  // BLE starts even without the MPU, so the gateway can still see the
  // sensor and report sensor_ok = 0 through the status characteristic.
  setupBle();
}

// ---------- Loop ----------
void loop() {
  unsigned long now = millis();

  if (limitChanged) {
    limitChanged = false;
    applyNewLimit(pendingLimit);
  }

  if (!sensorOk && now - lastMpuRetry >= MPU_RETRY_MS) {
    lastMpuRetry = now;
    sensorOk = initMpu();
    if (!sensorOk) errCount++;
  }

  if (sensorOk && now - lastSample >= SAMPLE_MS) {
    lastSample = now;
    float mag;
    if (readMpu(mag)) {
      samples[sampleIdx] = mag;
      sampleIdx = (sampleIdx + 1) % AVG_SAMPLES;
      if (sampleCount < AVG_SAMPLES) sampleCount++;

      float sum = 0;
      for (int i = 0; i < sampleCount; i++) sum += samples[i];
      currentValue = sum / sampleCount;

      setFloat(chValue, currentValue, 2);  // the gateway pulls this

      char acc[48];
      snprintf(acc, sizeof(acc), "%.2f;%.2f;%.2f", accX, accY, accZ);
      setText(chAccel, acc);
      evaluateAlarm();
    } else {
      errCount++;
      sensorOk = false;  // retry init after MPU_RETRY_MS
      Serial.println("[MPU] read failed");
    }
  }

  static unsigned long lastStatus = 0;
  if (now - lastStatus >= 1000) {
    lastStatus = now;
    updateStatus();
    Serial.printf("gyro %.2f deg/s | acc %.2f;%.2f;%.2f m/s2 | limit %.1f | "
                  "alarm %d | conn %d\n",
                  currentValue, accX, accY, accZ, limitValue, alarmActive,
                  clientConnected);
  }

  delay(5);
}
