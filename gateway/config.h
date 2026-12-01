#pragma once

// ---------- Wi-Fi (lab network) ----------
#define WIFI_SSID     "ESP32"
#define WIFI_PASSWORD "Ez1jelszo"

// ---------- MQTT ----------
#define MQTT_HOST     "192.168.0.99"   // broker as seen from the ESP side
#define MQTT_PORT     1883
// Change to something unique for your team: the lab broker is shared.
#define TOPIC_PREFIX  "szh"
#define MQTT_KEEPALIVE_S   15
#define MQTT_RETRY_MS      5000

// ---------- Sensors ----------
// Sensors advertise as "SZH-S<n>"; n = 1..MAX_SENSORS maps to MQTT id "s<n>".
// The ESP32 BLE stack allows at most 3 simultaneous connections by default.
#define MAX_SENSORS   1
#define NAME_PREFIX   "SZH-S"

// ---------- Virtual accelerometer sensor ----------
// 1 = publish the accelerometer of physical sensor 1 as a separate sensor
//     "s<VIRTUAL_ACCEL_ID>" (topics .../sensor/s2/accel and .../sensor/s2/status).
//     Sensor s1 then carries the gyro only. One board -> two dashboard sensors.
// 0 = every physical sensor publishes its own accel under its own id.
// VIRTUAL_ACCEL_ID must not be used by a physical sensor (> MAX_SENSORS).
#define VIRTUAL_ACCEL_SENSOR 1
#define VIRTUAL_ACCEL_ID     2

// ---------- BLE UUIDs (must match sensor/config.h) ----------
#define SERVICE_UUID     "9563fa27-a607-41b8-9479-1e1d11edebaa"
#define CHAR_VALUE_UUID  "b9ed606e-f854-4538-903a-34838e58a157"  // READ
#define CHAR_LIMIT_UUID  "9636aad5-e4eb-474a-a124-7d807a0ebb1a"  // READ, WRITE
#define CHAR_ALARM_UUID  "9f0a0e33-1c38-4414-b519-0dc36b7d6700"  // READ, NOTIFY
#define CHAR_STATUS_UUID "28a42d89-02fc-4b0f-815c-07c5694bc2a7"  // READ
#define CHAR_ACCEL_UUID  "079d536c-374d-41e1-bcf4-199253a0defe"  // READ (optional)

// ---------- Limit ----------
#define DEFAULT_LIMIT  100.0f   // deg/s, used until Node-RED sends one
#define LIMIT_MIN      0.0f
#define LIMIT_MAX      1000.0f

// ---------- Timing ----------
#define POLL_MS            2000   // read each sensor's value this often
#define STATUS_MS          10000  // republish each sensor's status
#define HEARTBEAT_MS       5000   // gateway heartbeat
#define SCAN_SECONDS       3      // length of one BLE scan
#define MAX_READ_FAILS     3      // consecutive failed reads -> sensor lost
#define BACKOFF_MIN_MS     2000   // reconnect backoff: 2 s, 4 s, ... 30 s
#define BACKOFF_MAX_MS     30000
