# Node-RED dashboard – setup guide

There are two versions of the flow. Use only one of them.

| File | Needs | Dashboard address |
|---|---|---|
| **`flows-core.json`** (recommended) | Only built-in Node-RED nodes. **No extra package.** | `http://localhost:1880/szh` |
| `flows.json` | The `node-red-dashboard` package | `http://localhost:1880/ui` |

---

## Version A: built-in nodes only (`flows-core.json`)

![Core dashboard (test run with a simulated gateway)](dashboard-core.png)

*Test run with simulated gateway data. Sensor S2 is offline in this test.*

The flow uses only these built-in nodes: `mqtt in`, `mqtt out`, `function`, `inject`, `websocket in`, `websocket out`, `http in`, `http response`, `template`, `comment`.

- The `http in` node serves the dashboard page at `/szh`.
- The page gets live data from Node-RED through a websocket at `/ws/szh`.
- The page draws the charts itself (SVG), so it does not need the internet.

### Procedure A1: Set the topic prefix

1. Open `flows-core.json` in a text editor.
2. Replace all `szh/` with `<yourprefix>/`.
3. Save the file.

**NOTE:** Do not change `/szh` or `/ws/szh`. These are the web addresses of the page, not MQTT topics. The replacement `szh/` → `<yourprefix>/` does not change them.

### Procedure A2: Import and deploy

1. In the Node-RED editor, open the menu (☰) and select **Import**.
2. Select `flows-core.json`. Select **Import**.
3. A new tab named **Sensor network (core)** opens.
4. Double-click an MQTT node. Make sure that the server is `localhost`, port `1883`.
5. Select **Deploy**.
6. Make sure that the MQTT nodes show **connected**.

**CAUTION:** IF YOU IMPORTED `flows.json` BEFORE, DELETE ITS TAB FIRST (DOUBLE-CLICK THE TAB → DELETE). TWO FLOWS ON THE SAME TOPICS ALSO PUBLISH THE LIMIT TWICE.

### Procedure A3: Open the dashboard

1. Open `http://localhost:1880/szh` in a browser.
2. Make sure that the top right of the page shows **Node-RED connected** (green).
3. If the VM is in bridged mode, you can also open `http://<VM_IP>:1880/szh` from your PC or phone.

The page shows **Node-RED disconnected** (red) when it loses the connection to Node-RED. It connects again by itself.

To test, use the table in Procedure 5 below. The test steps are the same for both versions.

### How version A operates

```
MQTT in  <prefix>/gw/#        ─┐
MQTT in  <prefix>/sensor/+/+  ─┤
MQTT in  <prefix>/cmd/limit   ─┼─► function "State + timeouts" ─► websocket out /ws/szh ─► browser
inject   tick every 1 s       ─┤                                └► MQTT out <prefix>/cmd/limit (retained)
websocket in /ws/szh          ─┘   (browser: "hello", "limit")

http in GET /szh ─► template (HTML page) ─► http response
```

- When a browser connects, it sends `hello`. The function then sends the full state and the chart history of the last 2 minutes.
- When you set the limit, the browser sends `limit`. The function checks the value (0 to 1000), publishes it, and sends a notification back.
- To add a third sensor:
  1. Add `'s3'` to `SENSORS` in the function.
  2. In the gateway, set `MAX_SENSORS` to 3.

  The page makes the new card by itself.

---

## Version B: node-red-dashboard (`flows.json`)

![Dashboard (test run with a simulated gateway)](dashboard.png)

*The screenshot is from a test run with simulated gateway data.*

## What the dashboard shows

| Group | Contents |
|---|---|
| **Gateway** | Communication state of the gateway, last heartbeat, Wi-Fi RSSI, uptime, number of sensors online, the shared limit |
| **Alarm limit** | One form. It sets the limit for **all** sensors. |
| **Sensor S1 / S2** | Communication state, alarm state, gyro value, accelerometer x/y/z, limit on the sensor, BLE RSSI, MPU6050 state, reconnect count |
| **Sensor S1 (gyro)** | Gyro value, alarm, limit on the sensor, gyro chart with the limit line |
| **Sensor S2 (accelerometer)** | Accelerometer x/y/z and chart. With the gateway setting `VIRTUAL_ACCEL_SENSOR 1`, S2 is the accelerometer of the S1 board ("Virtual sensor" on the card). S2 has no alarm: the shared limit is in deg/s. |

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
inject   "tick every 1 s"         ─┘                                ─► S1 chart: gyro (value + limit)
                                                                    ─► S2 chart: accel (x, y, z)

ui_form "Alarm limit" ─► function "Validate limit" ─► MQTT out <prefix>/cmd/limit (QoS 1, retained)
                                                   └► notification
```

- The **State + timeouts** function keeps the last state of the gateway and of each sensor in its context.
- The 1 s tick does the timeout checks: 15 s for the gateway heartbeat and 6 s for the sensor values.
- The function ignores the first part of the topic, so you change the prefix only in the MQTT nodes.
- To change which chart a sensor shows, edit `CHART` in the function, for example `{ s1: 'accel', s2: 'gyro' }`. Then change the label of the chart node to match.
- To add a third sensor:
  1. Add `'s3'` to `SENSORS` in the function, and add `s3: 'gyro'` or `s3: 'accel'` to `CHART`.
  2. Increase the number of outputs to 7. The output order is: gateway card, cards (S1, S2, S3), charts (S1, S2, S3).
  3. Copy a sensor group with its card and its chart.
  4. Connect the new outputs.
  5. In the gateway, set `MAX_SENSORS` to 3.
