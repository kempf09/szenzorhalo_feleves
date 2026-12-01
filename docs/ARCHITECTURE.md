# Sensor network – architecture

Central display of sensor measurements and alarms. Sensors speak only BLE, the
central Node-RED speaks only MQTT, and an ESP32 gateway bridges the two.

The design handles **N sensors** (2 by default), which covers the 3-person
variant of the assignment: every sensor has its own chart, alarm indicator and
status indicator, and the alarm limit is **shared by all sensors**.

---

## 1. Components

```mermaid
flowchart LR
    subgraph BLE["BLE world"]
        S1["Sensor node 1<br/>ESP32<br/>GATT server<br/>(SZH-S1)"]
        S2["Sensor node 2<br/>ESP32<br/>GATT server<br/>(SZH-S2)"]
    end
    GW["Gateway<br/>ESP32<br/>BLE central + Wi-Fi<br/>MQTT client"]
    B[("MQTT broker<br/>Mosquitto<br/>192.168.0.99 / 10.0.6.149 :1883")]
    NR["Node-RED<br/>Dashboard"]

    S1 -- "read value (pull)<br/>notify alarm (push)<br/>write limit" --- GW
    S2 -- "read value (pull)<br/>notify alarm (push)<br/>write limit" --- GW
    GW -- "publish value / alarm / status<br/>heartbeat + LWT" --> B
    B -- "cmd/limit" --> GW
    B -- "subscribe szh/#" --> NR
    NR -- "publish cmd/limit" --> B
```

| Component | Hardware / SW | Role |
|-----------|---------------|------|
| Sensor node | ESP32, BLE peripheral (GATT server) | Measures, keeps the alarm limit, decides alarm state, notifies on alarm change |
| Gateway | ESP32, BLE central + Wi-Fi STA + PubSubClient | Discovers and connects to sensors, polls values, forwards alarms, writes the limit, reports sensor and own health |
| Broker | Mosquitto (lab server) | MQTT broker. ESP side: `192.168.0.99:1883`, Node-RED side: `10.0.6.149:1883` |
| Central | Node-RED + `node-red-dashboard` | Charts, alarm LEDs, limit setting, GW and sensor communication status |

Responsibility split: **the sensor decides whether it is in alarm** (the limit
lives on the sensor). The gateway only forwards. If Wi-Fi/MQTT goes down, the
sensor still detects alarms correctly with the last limit it received.

---

## 2. Sensor node (BLE GATT server)

### 2.1 Measurement source

**MPU6050 gyroscope** (I²C, SDA = GPIO21, SCL = GPIO22). The accelerometer and
GPS from the earlier project are not used.

- Measured value = **angular rate magnitude** in deg/s:
  `sqrt(gx² + gy² + gz²)`. One number per sensor, so it charts and compares
  against a single limit easily.
- Gyro range ±500 °/s, digital low-pass filter 5 Hz.
- Sampling every 100 ms, with a moving average over 5 samples (0.5 s window).
- If the MPU6050 is missing or a read fails, BLE keeps running, `sensor_ok`
  goes to 0 in `status`, and the sensor retries init every 2 s.
- Demo: rotate the board quickly to cross the limit.

### 2.2 GATT layout

Advertised name: `SZH-S<n>` (e.g. `SZH-S1`). The gateway finds sensors **by
service UUID**, not by hard-coded MAC, and takes the sensor ID from the name.

Service UUID: `9563fa27-a607-41b8-9479-1e1d11edebaa`

| Characteristic | UUID | Props | Format | Meaning |
|----------------|------|-------|--------|---------|
| `value` | `b9ed606e-f854-4538-903a-34838e58a157` | READ | ASCII float, e.g. `"37.42"` | Current angular rate magnitude (deg/s). The gateway **pulls** this. |
| `limit` | `9636aad5-e4eb-474a-a124-7d807a0ebb1a` | READ, WRITE | ASCII float, e.g. `"100.0"` | Alarm limit in deg/s (valid 0–1000, default 100). Stored in NVS (`Preferences`) so it survives a reboot. Invalid writes are ignored. |
| `alarm` | `9f0a0e33-1c38-4414-b519-0dc36b7d6700` | READ, NOTIFY (+ BLE2902) | `"1"` = alarm, `"0"` = cleared | **Pushed** on every state change. |
| `status` | `28a42d89-02fc-4b0f-815c-07c5694bc2a7` | READ | ASCII `"<uptime_s>,<sensor_ok>,<err_count>"` | Sensor self-diagnostics |
| `accel` | `079d536c-374d-41e1-bcf4-199253a0defe` | READ | ASCII `"x;y;z"` in m/s², e.g. `"0.12;-0.05;9.81"` | Latest acceleration sample. Display only: no alarm on it. The gateway pulls it together with `value`. |

ASCII payloads cost a few bytes but are easy to check with LightBlue or BLE
Scanner, the same way we tested in class.

### 2.3 Alarm logic (with hysteresis)

```mermaid
stateDiagram-v2
    [*] --> NORMAL
    NORMAL --> ALARM: value > limit<br/>notify "1"
    ALARM --> NORMAL: value < limit - HYST<br/>notify "0" (acknowledgement)
```

- `HYST` = 10 deg/s (configurable) so the alarm does not flicker around the limit.
- The state is re-evaluated after every sample **and** right after a new limit
  is written, so changing the limit can trigger or clear an alarm on the spot.
- Notify is sent only on transitions. The current state can always be read.

### 2.4 Connection handling

- `onDisconnect` → restart advertising immediately. Without this the sensor
  cannot be reached again after one disconnect.
- One central at a time (the gateway).

---

## 3. Gateway (ESP32, BLE ↔ MQTT)

### 3.1 Build notes

- Wi-Fi + BLE together don't fit the default partition: **Tools → Partition
  Scheme → Huge APP**.
- Wi-Fi and BLE share one radio. Keep BLE scans short (3–5 s) and don't scan
  while all sensors are connected.

### 3.2 Main loop (non-blocking)

```mermaid
flowchart TD
    L([loop]) --> W{Wi-Fi up?}
    W -- no --> WR[reconnect Wi-Fi<br/>non-blocking, retry 5 s] --> L
    W -- yes --> M{MQTT connected?}
    M -- no --> MR["connect with LWT<br/>szh/gw/status = offline (retained)<br/>then publish online, subscribe cmd/limit"] --> L
    M -- yes --> ML[client.loop]
    ML --> Q[drain alarm queue<br/>publish alarms]
    Q --> SM["per sensor state machine<br/>(see 3.3)"]
    SM --> HB{5 s elapsed?}
    HB -- yes --> HP[publish heartbeat] --> L
    HB -- no --> L
```

Rules:

- **No `delay()` and no blocking `while` loops** in the main path. The class
  examples use `while(!connected) delay(...)`, which freezes BLE handling as
  well.
- **The BLE notify callback never calls MQTT.** It runs on the BLE stack's
  task. It only pushes `{sensorIdx, alarm}` into a FreeRTOS queue (or sets
  volatile flags), and `loop()` publishes.

### 3.3 Per-sensor state machine

```mermaid
stateDiagram-v2
    [*] --> SCANNING
    SCANNING --> CONNECTING: found device with service UUID
    CONNECTING --> SYNC: connect OK, characteristics found
    CONNECTING --> SCANNING: fail (backoff 2s, 4s, ... max 30s)
    SYNC --> ONLINE: write current limit,<br/>read alarm, register notify
    ONLINE --> ONLINE: every POLL_MS read value -> publish
    ONLINE --> LOST: disconnect callback<br/>or 3 consecutive read failures
    LOST --> SCANNING: publish status offline
```

Per sensor the gateway tracks `state`, `rssi`, `lastReadMs`, `failCount`,
`reconnects`, and `limitOnSensor` (read back after a write).

On every (re)connect the `SYNC` step **writes the current limit** to the sensor.
A sensor that was offline while the limit changed is therefore brought up to
date automatically.

### 3.4 Limit propagation

1. Node-RED publishes `szh/cmd/limit` = `"120.0"` (**retained**).
2. The gateway receives it (it also gets the retained value right after it
   subscribes, so it learns the limit after its own reboot), stores it in RAM
   and NVS, and writes it to **every ONLINE sensor**.
3. The gateway reads the `limit` characteristic back and reports it in each
   sensor's `status` → Node-RED shows the limit each sensor actually has, which
   confirms the setting was applied.

---

## 4. MQTT interface

Prefix: `szh/` (change it to something unique for your team, because the lab
broker is shared). `<id>` = `s1`, `s2`, ...

| Topic | Direction | QoS / retain | Payload | Notes |
|-------|-----------|--------------|---------|-------|
| `szh/gw/status` | GW → NR | 0 (LWT: 1) / **retained** | `online` / `offline` | `offline` is the **LWT** (last will). Published as `online` right after connect. |
| `szh/gw/heartbeat` | GW → NR | 0 / no | `{"uptime":123,"wifiRssi":-58,"sensors":2,"online":2,"limit":100.0}` | Every 5 s. The keep-alive signal. |
| `szh/sensor/<id>/value` | GW → NR | 0 / no | `37.42` | Plain number, goes straight into the chart |
| `szh/sensor/<id>/accel` | GW → NR | 0 / no | `{"x":0.12,"y":-0.05,"z":9.81}` | m/s², every poll (2 s). Skipped if the sensor has no `accel` characteristic |
| `szh/sensor/<id>/alarm` | GW → NR | 0 / **retained** | `1` / `0` | On change (from BLE notify) and after (re)sync |
| `szh/sensor/<id>/status` | GW → NR | 0 / **retained** | `{"conn":"online","rssi":-67,"limit":100.0,"reconnects":1,"sensorOk":true,"sensorUptime":812,"errCount":0}` | On change and every 10 s. Offline: `{"conn":"offline","reconnects":1}`. `conn` ∈ `online`/`offline`/`connecting` |
| `szh/cmd/limit` | NR → GW | 1 / **retained** | `120.0` | Shared limit for all sensors (deg/s) |

**Virtual accelerometer sensor** (`VIRTUAL_ACCEL_SENSOR 1` in `gateway/config.h`,
the default). One physical board appears as two sensors:

- `s1` carries the gyro: `value`, `alarm`, `status`.
- `s2` carries the accelerometer of the same board: `accel` and `status`. Its
  status has `"virtual":true,"source":"s1"` and follows the connection of s1.
  `s2` has no alarm, because the shared limit is in deg/s.

With `VIRTUAL_ACCEL_SENSOR 0`, every physical sensor publishes its own `accel`
under its own id. Then set `MAX_SENSORS` to the number of boards.

PubSubClient can only **publish** at QoS 0 (it subscribes at QoS 1, and the
LWT is QoS 1). On the lab LAN that is fine, and retained messages still give
Node-RED the latest state after a reconnect. The gateway also republishes every
sensor's status and alarm each time it reconnects to MQTT.

Node-RED subscriptions use the wildcards from class:
`szh/sensor/+/value`, `szh/sensor/+/alarm`, `szh/sensor/+/status`, `szh/gw/#`.

**MQTT client settings on the gateway:** client ID `szh-gw-<mac>` (must be
unique on the broker, otherwise two clients kick each other off),
`keepAlive = 15 s`, LWT `szh/gw/status`, `offline`, QoS 1, retained.

---

## 5. Node-RED (central)

### 5.1 Dashboard layout

```
┌──────────────── Gateway ────────────────┐
│ ● GW: ONLINE        last heartbeat 2 s  │
│ Wi-Fi RSSI -58 dBm   uptime 01:23:45    │
├──────────── Alarm limit ────────────────┤
│ [ 100.0 ] [Set]     (applies to all)    │
├──── Sensor S1 ───────┬──── Sensor S2 ───┤
│ ● comm: ONLINE       │ ● comm: OFFLINE  │
│ ● ALARM              │ ○ normal         │
│ limit on sens. 100.0 │ limit on sensor –│
│ ┌ chart ──────────┐  │ ┌ chart ──────┐  │
│ │ value + limit   │  │ │             │  │
│ └─────────────────┘  │ └─────────────┘  │
└──────────────────────┴──────────────────┘
```

Each chart also draws the limit as a second series, so you can see where the
alarm should trigger.

### 5.2 Flow outline

```mermaid
flowchart LR
    A["mqtt in<br/>szh/sensor/+/value"] --> F1["function<br/>topic → sensor id<br/>msg.topic = id"] --> C1["ui_chart per sensor<br/>(switch on id)"]
    B["mqtt in<br/>szh/sensor/+/alarm"] --> F2[switch by id] --> L1["ui_led / ui_text<br/>alarm"]
    S["mqtt in<br/>szh/sensor/+/status"] --> J[json] --> F3["per-sensor comm<br/>status + limit"]
    G1["mqtt in<br/>szh/gw/status"] --> GS["GW status<br/>(LWT)"]
    G2["mqtt in<br/>szh/gw/heartbeat"] --> WD["trigger node<br/>watchdog 15 s"] --> GS
    V["value msgs"] --> WS["trigger node per sensor<br/>staleness 3×POLL"] --> F3
    U["ui_numeric + button"] --> V2[validate range] --> O["mqtt out<br/>szh/cmd/limit, retained"]
```

### 5.3 Two levels of communication status

| Level | Source | Rule shown on the dashboard |
|-------|--------|------------------------------|
| **Gateway** | LWT on `szh/gw/status` + heartbeat watchdog | `ONLINE` when status = online **and** a heartbeat arrived within 15 s. `OFFLINE` when LWT = offline. `NO HEARTBEAT` when status says online but heartbeats stopped (the broker hasn't noticed yet) |
| **Sensor** | `status.conn` from the gateway + value staleness timer in Node-RED | `ONLINE` / `CONNECTING` / `OFFLINE` as reported. If the **GW is offline**, every sensor shows `UNKNOWN`, because no information is available about them |

The heartbeat watchdog is needed in addition to LWT because the broker fires the
LWT only after 1.5 × keep-alive (≈ 22 s), and not at all if the gateway is
alive but stuck.

---

## 6. Timing parameters

| Parameter | Value | Where |
|-----------|-------|-------|
| Sensor sample period | 100 ms, 5-sample average | sensor |
| Alarm hysteresis | 10 deg/s | sensor |
| Value poll period (`POLL_MS`) | 2 s | gateway |
| Heartbeat period | 5 s | gateway |
| Sensor status republish | 10 s + on change | gateway |
| MQTT keep-alive | 15 s | gateway |
| GW heartbeat watchdog | 15 s (3 missed) | Node-RED |
| Sensor staleness timeout | 6 s (3 × poll) | Node-RED |
| BLE reconnect backoff | 2 → 30 s | gateway |

---

## 7. Failure scenarios (what the dashboard shows)

| Event | Detected by | Dashboard |
|-------|-------------|-----------|
| Sensor powered off / out of range | GW BLE disconnect callback / read failures | that sensor `OFFLINE`, chart stops, the others keep working |
| Sensor reboots | same, then reconnect | `OFFLINE` → `CONNECTING` → `ONLINE`. Limit re-written in SYNC |
| Gateway powered off / Wi-Fi lost | broker LWT + heartbeat watchdog | GW `OFFLINE`, all sensors `UNKNOWN` |
| Gateway firmware stuck | heartbeat watchdog | GW `NO HEARTBEAT` |
| Limit changed while a sensor is offline | – | sensor gets it at next SYNC. `limit on sensor` shows the mismatch until then |
| Node-RED restarts | retained topics | state restored immediately (GW status, alarms, sensor status, limit) |
| Value crosses limit | sensor | alarm LED on (push), off again below `limit − HYST` |

---

## 8. Repository layout (planned)

```
docs/
  ARCHITECTURE.md        ← this file
sensor/
  sensor.ino             BLE GATT server, measurement, alarm logic
  config.h               sensor ID, pins, UUIDs, limit/hysteresis
gateway/
  gateway.ino            Wi-Fi + MQTT + BLE central
  config.h               SSID, broker, topic prefix, timings, UUIDs
common/
  szh_uuids.h            shared UUID definitions (copied into both sketches)
nodered/
  flows.json             importable Node-RED flow + dashboard
```

## 9. Implementation order

1. **Sensor** firmware, tested from a phone (LightBlue): read value, write
   limit, receive alarm notify.
2. **Gateway BLE part**, one sensor, output only on serial.
3. **Gateway MQTT part**: LWT, heartbeat, value/alarm/status publishing,
   `cmd/limit` subscription. Test with `mosquitto_sub -v -t 'szh/#'`.
4. **Node-RED** flow and dashboard.
5. Second sensor plus failure tests (section 7).

## 10. Open decisions

- Team size: 1–2 (a single sensor is enough) or 3 (multiple sensors required).
  The design supports both. Only `MAX_SENSORS` changes.
- Topic prefix: must be unique on the shared lab broker.
