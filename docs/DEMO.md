# Demo script (max. 5 minutes)

## Before the teacher arrives (not part of the 5 minutes)

- [ ] Mosquitto running on the VM (`sudo systemctl status mosquitto` → active)
- [ ] Node-RED running, flow deployed, MQTT nodes **connected**
- [ ] Gateway and sensor powered (USB power bank for the sensor, so you can move it freely)
- [ ] Dashboard open full screen: `http://localhost:1880/ui`
- [ ] A second window with the architecture diagram (`docs/ARCHITECTURE.md`, section 1)
- [ ] A terminal, ready but hidden: `mosquitto_sub -h localhost -v -t '<prefix>/#'`
- [ ] Limit set to **100** (so the demo starts with no alarm)
- [ ] Sensor lying flat and still on the table

Rehearse once with a stopwatch. The gateway LWT step needs about 25 s of waiting, and you fill that time by talking.

---

## The script

### 0:00 – 0:30 · Architecture

**Show:** the architecture diagram.

**Say:**
> "Our system has three parts. The sensor is an ESP32 with an MPU6050 gyroscope and accelerometer. It has no Wi-Fi connection, only BLE. The gateway is a second ESP32: it talks BLE to the sensor and MQTT over Wi-Fi to the central unit. The central unit is Node-RED, with a Mosquitto broker."

> "The sensor is a BLE GATT server. The measured value is read by the gateway, so that is pull. The alarm is a BLE notification, so that is push. The limit is a writable characteristic."

### 0:30 – 1:15 · The dashboard and the measurement (pull)

**Show:** switch to the dashboard.

**Say:**
> "Here is the gateway status: online, with a heartbeat every 5 seconds. Below it are the two sensor displays. S1 shows the gyroscope, the rotation speed in degrees per second. S2 shows the accelerometer of the same board."

**Do:** pick up the sensor and rotate it slowly, then tilt it to the side.

**Say:**
> "The gateway reads the value every 2 seconds over BLE and publishes it to MQTT. You can see the gyro chart rise when I rotate it. On S2, z is about 9.8, which is gravity, and it moves to x or y when I tilt the board."

### 1:15 – 2:30 · Setting the limit and the alarm (push + acknowledgement)

**Do:** type `30` in the limit form and select **Set for all sensors**.

**Say:**
> "I set the alarm limit from the central unit. Node-RED publishes it as a retained MQTT message. The gateway writes it to the sensor over BLE, then reads it back. The 'Limit on sensor' field shows 30, so the sensor confirmed it. The red line on the chart moved to 30 as well."

**Do:** rotate the sensor fast.

**Say:**
> "The value goes above the limit. The sensor itself detects this and sends a BLE notification. The gateway forwards it to MQTT at once. The alarm turns red, and the LED on the sensor lights up."

**Do:** put the sensor down and hold it still.

**Say:**
> "When the value drops back below the limit, the sensor sends the acknowledgement, and the alarm returns to normal. We use 10 degrees per second of hysteresis so the alarm doesn't flicker at the limit."

### 2:30 – 3:30 · Sensor communication lost

**Do:** disconnect the sensor's power.

**Say:**
> "Now I disconnect the sensor. The gateway detects the BLE disconnect and reports the sensor offline. The gateway itself stays online. This is the communication status on the sensor level."

*(Wait until the sensor card shows **OFFLINE**, a few seconds.)*

**Do:** reconnect the sensor's power.

**Say:**
> "When it comes back, the gateway finds it by its BLE service ID, reconnects, and writes the current limit to it again. So a sensor that was offline never keeps an old limit."

*(Wait for **CONNECTING** → **ONLINE**.)*

### 3:30 – 4:30 · Gateway communication lost (LWT + heartbeat)

**Do:** disconnect the gateway's power.

**Say, while waiting** (this fills the ~25 s):
> "Now the gateway disappears. We check it two ways. The first is the heartbeat: the gateway publishes one every 5 seconds, and if none arrives for 15 seconds, Node-RED shows 'NO HEARTBEAT'."

*(The gateway card turns orange at ~15 s.)*

> "The second is the MQTT last will. The gateway registered an 'offline' last-will message when it connected. The broker publishes it automatically when the keep-alive runs out, after about 22 seconds."

*(The gateway card turns red: **OFFLINE**.)*

> "The sensor statuses show 'unknown', because without the gateway we have no information about them, and we don't want to show a false 'online'."

**Do:** reconnect the gateway's power.

**Say:**
> "When the gateway reconnects, it publishes 'online' and sends all states again. Because the messages are retained, even a Node-RED restart gets the latest state immediately."

*(Wait for **ONLINE**, about 5–10 s.)*

### 4:30 – 5:00 · Summary

**Say:**
> "To summarise:
> - Measurement is pulled over BLE, alarms are pushed over BLE, and the gateway forwards everything to MQTT.
> - The limit is set centrally and confirmed by the sensor.
> - Communication status is shown separately for the gateway, with heartbeat and last will, and for each sensor.
>
> Thank you, we're happy to answer questions."

---

## If something goes wrong

| Problem | What to do |
|---|---|
| The dashboard shows no data | Show the hidden terminal. `mosquitto_sub` proves the MQTT messages arrive. Then check the prefix in Node-RED. |
| The sensor doesn't reconnect within 30 s | Press RESET on the sensor. The gateway retries with backoff, up to 30 s. |
| The gateway doesn't come back online | Press RESET on the gateway. Wi-Fi + MQTT take about 5–10 s. |
| The alarm doesn't trigger | Set the limit lower (e.g. `15`), or rotate faster. |
| Time is short | Skip the gateway-loss step, and only explain the LWT and heartbeat in words. |

## Likely teacher questions

- **"Why does the sensor decide the alarm, not the gateway?"**
  If Wi-Fi or MQTT is down, the sensor still detects the alarm with its last limit. The limit is also stored in flash, so it survives a sensor reboot.
- **"Why do you need the heartbeat if you have the last will?"**
  The last will only fires after 1.5 × keep-alive (≈ 22 s), and never if the gateway is stuck but its TCP connection is alive. The heartbeat catches both.
- **"Where is the pull and where is the push?"**
  Pull: the gateway reads the `value` characteristic every 2 s. Push: the sensor sends a `notify` on the `alarm` characteristic. Upward to Node-RED, everything is MQTT push.
- **"Is S2 a separate sensor?"**
  S2 is the accelerometer of the same board, published by the gateway as a separate sensor (`VIRTUAL_ACCEL_SENSOR`). With a second board, one setting change makes it a real second sensor.
- **"What QoS do you use?"**
  The last will and the subscriptions use QoS 1. PubSubClient can only publish at QoS 0. The state messages are retained, so a client that reconnects gets the latest state.
