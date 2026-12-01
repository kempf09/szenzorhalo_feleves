#pragma once

// ---------- Sensor identity ----------
// Every sensor node gets a unique ID -> BLE name "SZH-S<ID>".
#define SENSOR_ID 1

// ---------- Pins ----------
#define LED_PIN 2  // on-board LED, lit while in alarm
// MPU6050: SDA = GPIO21, SCL = GPIO22 (default Wire pins)

// ---------- BLE UUIDs (must match the gateway) ----------
#define SERVICE_UUID     "9563fa27-a607-41b8-9479-1e1d11edebaa"
#define CHAR_VALUE_UUID  "b9ed606e-f854-4538-903a-34838e58a157"  // READ
#define CHAR_LIMIT_UUID  "9636aad5-e4eb-474a-a124-7d807a0ebb1a"  // READ, WRITE
#define CHAR_ALARM_UUID  "9f0a0e33-1c38-4414-b519-0dc36b7d6700"  // READ, NOTIFY
#define CHAR_STATUS_UUID "28a42d89-02fc-4b0f-815c-07c5694bc2a7"  // READ
#define CHAR_ACCEL_UUID  "079d536c-374d-41e1-bcf4-199253a0defe"  // READ

// ---------- Measurement ----------
// Measured value = magnitude of the angular rate, in deg/s:
//   sqrt(gx^2 + gy^2 + gz^2)
#define SAMPLE_MS      100   // read the MPU6050 every 100 ms
#define AVG_SAMPLES    5     // moving average over 5 samples (0.5 s window)

// ---------- Alarm ----------
#define DEFAULT_LIMIT  100.0f  // deg/s, used until the gateway writes one
#define HYSTERESIS     10.0f   // alarm clears below (limit - HYSTERESIS)
#define LIMIT_MIN      0.0f
#define LIMIT_MAX      1000.0f // MPU6050 range is set to +-500 deg/s per axis

// ---------- Diagnostics ----------
#define MPU_RETRY_MS   2000  // retry MPU6050 init this often if it failed
