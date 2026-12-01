# Node-RED dashboard – setup guide

![Dashboard (test run with a simulated gateway)](dashboard.png)

*The screenshot is from a test run with simulated gateway data. Sensor S2 is offline in this test.*

## What the dashboard shows

| Group | Contents |
|---|---|
| **Gateway** | Communication state of the gateway, last heartbeat, Wi-Fi RSSI, uptime, number of sensors online, the shared limit |
| **Alarm limit** | One form. It sets the limit for **all** sensors. |
| **Sensor S1 / S2** | Communication state, alarm state, gyro value, accelerometer x/y/z, limit on the sensor, BLE RSSI, MPU6050 state, reconnect count, gyro chart with the limit line, accelerometer chart (x, y, z) |

### Status colours

| Item | Green | Orange | Red | Grey |
|---|---|---|---|---|
| Gateway | `ONLINE`: status online and heartbeat in the last 15 s | `NO HEARTBEAT`: status online, but no heartbeat for 15 s | `OFFLINE`: the broker sent the LWT | `UNKNOWN` / `WAITING`: no data yet |
| Sensor communication | `ONLINE` | `CONNECTING`, or `NO DATA` (online, but no value for 6 s) | `OFFLINE` | `UNKNOWN`: the gateway is not online, so there is no information about the sensor |
| Alarm | `normal` | – | `ALARM` | Sensor not online. The text shows `(last known)`. |

If the limit on a sensor is different from the shared limit, the card shows **(not yet applied)**.

---

## Procedure 1: Install Node-RED and the dashboard

Do this procedure only if Node-RED is not installed on the VM.

1. Install Node-RED. Use the official script:
   ```bash
   bash <(curl -sL https://github.com/node-red/linux-installers/releases/latest/download/update-nodejs-and-nodered-deb)
   ```
2. Start Node-RED as a service and enable it at boot:
   ```bash
   sudo systemctl enable --now nodered
   ```
3. Open the editor in the VM browser: `http://localhost:1880`.
4. Open the menu (☰, top right) and select **Manage palette → Install**.
5. Find **node-red-dashboard**. Select **install**.

**NOTE:** The flow uses `node-red-dashboard` (Dashboard 1). The flow does not operate with `@flowfuse/node-red-dashboard` (Dashboard 2.0).

---

## Procedure 2: Set the topic prefix

The flow uses the prefix `szh`. If your gateway uses a different `TOPIC_PREFIX`, do one of these:

- **Before you import:** open `flows.json` in a text editor. Replace all `szh/` with `<yourprefix>/`. Save the file.
- **After you import:** double-click each of the 4 MQTT nodes and change the topic:
  - `szh/gw/#`
  - `szh/sensor/+/+`
  - `szh/cmd/limit` (MQTT in)
  - `szh/cmd/limit` (MQTT out)

**CAUTION:** THE PREFIX MUST BE THE SAME IN THE GATEWAY AND IN NODE-RED. IF THE PREFIXES ARE DIFFERENT, THE DASHBOARD SHOWS NO DATA.

---

## Procedure 3: Import the flow

1. In the Node-RED editor, open the menu (☰) and select **Import**.
2. Select **select a file to import**. Select `nodered/flows.json`.
   You can also paste the file contents into the text box.
3. Select **Import**.
4. A new tab named **Sensor network** opens.
5. Double-click an MQTT node. Select the pencil icon next to **Server** (`Local Mosquitto`).
6. Make sure that **Server** is `localhost` and **Port** is `1883`.
   If Mosquitto is on a different computer, write its IP address here.
7. Select **Update**, then **Done**.
8. Select **Deploy** (top right).
9. Make sure that each MQTT node shows a green **connected** label.

---

## Procedure 4: Open the dashboard

1. Open `http://localhost:1880/ui` in a browser.
2. If the VM is in bridged mode, you can also open the dashboard from your PC or phone at `http://<VM_IP>:1880/ui`.

---

## Procedure 5: Test the dashboard

Power on the gateway and the sensors first.

| Step | Action | Expected result |
|---|---|---|
| 1 | Open the dashboard. | Gateway `ONLINE`. Each connected sensor `ONLINE`. The charts start to move. |
| 2 | Put the sensor flat on the table. | Accelerometer chart: `z` is approximately 9.8. `x` and `y` are approximately 0. |
| 3 | Type `30` in the limit form. Select **Set for all sensors**. | Notification "Limit set to 30.0 deg/s". The red limit line moves to 30. "Limit on sensor" changes to 30.0. |
| 4 | Turn the sensor quickly. | Alarm `ALARM` (red). The blue LED on the sensor comes on. |
| 5 | Hold the sensor still. | Alarm `normal` (green). |
| 6 | Type `5000`. Select **Set for all sensors**. | Notification "Invalid limit". The limit does not change. |
| 7 | Disconnect the power from one sensor. | After a few seconds, that sensor shows `OFFLINE` (red). The other sensor continues to operate. |
| 8 | Connect the power to the sensor again. | `CONNECTING` and then `ONLINE`. The sensor gets the current limit. |
| 9 | Disconnect the power from the gateway. | After approximately 15 s: Gateway `NO HEARTBEAT`. After approximately 22 s: `OFFLINE` (LWT). All sensors show `UNKNOWN`. |
| 10 | Restart Node-RED: `sudo systemctl restart nodered`. Refresh the browser. | The state comes back immediately from the retained messages. |

---

## How the flow operates

```
MQTT in  <prefix>/gw/#            ─┐
MQTT in  <prefix>/sensor/+/+      ─┼─► function "State + timeouts" ─► gateway card
MQTT in  <prefix>/cmd/limit       ─┤                                ─► sensor cards (S1, S2)
inject   "tick every 1 s"         ─┘                                ─► gyro charts  (value + limit)
                                                                    ─► accel charts (x, y, z)

ui_form "Alarm limit" ─► function "Validate limit" ─► MQTT out <prefix>/cmd/limit (QoS 1, retained)
                                                   └► notification
```

- The **State + timeouts** function keeps the last state of the gateway and of each sensor in its context.
- The 1 s tick does the timeout checks: 15 s for the gateway heartbeat and 6 s for the sensor values.
- The function ignores the first part of the topic, so you change the prefix only in the MQTT nodes.
- To add a third sensor:
  1. Add `'s3'` to `SENSORS` in the function.
  2. Increase the number of outputs to 10. The output order is: gateway card, cards, gyro charts, accel charts.
  3. Copy a sensor group with its card and its charts.
  4. Connect the new outputs.
  5. In the gateway, set `MAX_SENSORS` to 3.
