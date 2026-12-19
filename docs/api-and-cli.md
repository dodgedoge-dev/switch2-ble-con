# Local Server API & Auxiliary CLI Specification

## 1. Resident Server Basics

- **Launch command**: `switch2con serve`
- **Default listen address**: `http://127.0.0.1:8720` (WebSocket is `ws://127.0.0.1:8720`, served on the same port)
- **Encoding / Format**: UTF-8 / `application/json`
- **Versioning**: `/api/v1/*` for REST, `/ws/v1/*` for WebSocket

### Common Response Format
Successful requests return HTTP `200` with `ok: true`. Errors return an appropriate 4xx / 5xx status code with the following payload:

```json
{
  "ok": false,
  "error": {
    "code": "INVALID_LEASE_MS",
    "message": "leaseMs must be an integer from 50 through 600."
  }
}
```

Common error codes: `INVALID_ARGUMENT`, `INVALID_LEASE_MS`, `FIRMWARE_MISSING`, `BTSTACK_NOT_STARTED`, `NOT_CONNECTED`, `TIMEOUT`, `INTERNAL_ERROR`.

---

## 2. HTTP REST API Reference

### 2.1 Health Check
#### `GET /api/v1/health`
Returns server liveness and capability metadata.

```json
{
  "ok": true,
  "service": "switch2con",
  "version": "1.0.0",
  "transport": "windows_btstack_winusb",
  "features": [
    "switch2_pro2_ble_v1",
    "switch2_extra_buttons_v1",
    "imu_motion30_v1",
    "wake_console_v1",
    "gamepad_input_lease_v1",
    "hd_rumble2_v1"
  ]
}
```

### 2.2 Connection Status, Input & Lease State
#### `GET /api/v1/status`
Returns the current session state, connection timing, input readiness, Input Lease state, and latest rumble snapshot.

```json
{
  "ok": true,
  "state": "connected",
  "inputReady": true,
  "pairingLtkReady": true,
  "localAddress": "02:00:00:00:00:01",
  "peerAddress": "02:00:00:00:00:02",
  "connectionTiming": {
    "requestedIntervalMs": 5.0,
    "actualIntervalMs": 5.0,
    "fastIntervalOk": true,
    "stateElapsedMs": 12450
  },
  "inputLease": {
    "supported": true,
    "active": true,
    "sequence": 42,
    "source": "python-bot",
    "durationMs": 200,
    "remainingMs": 143,
    "expirationCount": 3,
    "lastExpiredAt": 1796931005.412
  },
  "rumble": {
    "sequence": 18,
    "epoch": 2,
    "leftMotor": 0.0,
    "rightMotor": 0.0
  }
}
```

### 2.3 Start Connection (Saved Reconnection / Initial Pairing)
#### `POST /api/v1/connect`
Starts HCI if not yet initialized, or calls `resume` if already running, and begins BLE advertising for the Switch 2 console.

- **Request body (all fields optional)**:
  - `allowPairing` (`bool`, default `false`): When `true`, deletes saved bonding keys (TLV entries) and advertises in fresh-pairing mode.
  - `wakeConsole` (`bool`, default `false`): When `true`, sends a `0x81` Wake advertisement after `wakeDelayMs` (or immediately if `0`).
  - `wakeDelayMs` (`int`, default `10000`, `0..60000`): Delay (ms) before sending the Wake advertisement.
  - `waitForReady` (`bool`, default `false`): When `true`, long-polls until `inputReady=true`.
  - `timeoutMs` (`int`, default `30000`): Maximum wait time (ms) when `waitForReady=true`.

```json
// Request
{
  "allowPairing": false,
  "wakeConsole": true,
  "wakeDelayMs": 10000
}

// Response (200 OK)
{
  "ok": true,
  "state": "advertising",
  "inputReady": false,
  "pairingLtkReady": true
}
```

#### `POST /api/v1/pair`
Shortcut for `POST /api/v1/connect` with `allowPairing: true, wakeConsole: false` (use while Switch 2 is on the "Change Grip/Order" screen). Supports `waitForReady` and `timeoutMs`.

### 2.4 Immediate Console Wake-up
#### `POST /api/v1/wake`
Immediately broadcasts an `ADV_IND` with Wake byte `0x81` to wake a paired Switch 2 console from sleep. Returns an error (`ALREADY_CONNECTED`) if already connected (`connected` / `le_connected`).

```json
// Request (optional body)
{ "waitForReady": true, "timeoutMs": 15000 }

// Response
{
  "ok": true,
  "state": "connected",
  "inputReady": true
}
```

### 2.5 Disconnect & Unpair
#### `POST /api/v1/disconnect`
Stops active BLE connections, advertising, and Wake timers, transitioning the session to `paused`. Realtek HCI and the BTstack Run Loop remain alive so the next `/api/v1/connect` or `/api/v1/wake` resumes immediately.

```json
{ "ok": true, "state": "paused" }
```

#### `POST /api/v1/unpair`
Drops any active BLE connection, stops advertising, and deletes all saved pairing keys (TLV / `le_device_db` and in-memory LTK/peer address) without entering fresh-pairing advertising mode. Works whether the BTstack session is running or stopped.

```json
{ "ok": true, "state": "paused", "pairingLtkReady": false, "peerAddress": null }
```

### 2.6 Submit Controller Input
#### `POST /api/v1/input`
Updates the controller state (buttons, sticks, optional IMU). Omitted buttons default to `false` and omitted stick axes default to `0`, so pressing only the A button requires just `{"buttons": {"A": true}}`.

```json
// Request
{
  "buttons": { "A": true, "ZR": true },
  "leftStick": { "x": 100, "y": 0 },
  "rightStick": { "x": 0, "y": -50 },
  "leaseMs": 250,
  "source": "my-app"
}

// Response
{
  "ok": true,
  "sequence": 43,
  "neutral": false,
  "leaseMs": 250
}
```

#### `POST /api/v1/input/neutral`
Resets all buttons and sticks to neutral and cancels any active Input Lease.

#### `GET /api/v1/input`
Returns the currently active button/stick/IMU state and latest sequence number.

### 2.7 HD Rumble 2 Snapshot
#### `GET /api/v1/rumble`
Returns the latest vibration motor intensity snapshot (`sequence`, `epoch`, `leftMotor`, `rightMotor`, `overflowCount`). For real-time streaming, use WebSocket `/ws/v1/events`.

### 2.8 Detailed Diagnostics
#### `GET /api/v1/diagnostics`
Returns detailed BTstack statistics (`aclInCount`, `aclOutCount`, `hciEventInCount`, `connectionAclInCount`, `aclRxStallCount`, `stackErrorCount`, `stackErrors`, `stateDurationsMs`, `recentEvents`, `logPath`).

### 2.9 Server Shutdown
#### `POST /api/v1/shutdown`
Executes `s2c_stop` / `s2c_destroy` (HCI OFF & Run Loop teardown) and cleanly exits the resident server process.

---

## 3. Input Schema & Input Lease (Auto-Neutral) Rules

### 3.1 Input JSON Schema
All fields are optional (defaulting to `false` or `0` when omitted).

- **`buttons`** (Object):
  - Face: `A`, `B`, `X`, `Y`
  - D-Pad: `DPAD_UP`, `DPAD_DOWN`, `DPAD_LEFT`, `DPAD_RIGHT`
  - Shoulders: `L`, `R`, `ZL`, `ZR`
  - System / Switch 2 Extra: `PLUS`, `MINUS`, `HOME`, `CAPTURE`, `C` (`CHAT`), `GL` (`GRIP_LEFT`), `GR` (`GRIP_RIGHT`)
  - Stick Press: `L_STICK_PRESS`, `R_STICK_PRESS`
- **`leftStick` / `rightStick`** (Object):
  - `x`: Integer `-100..100` (left `-100` to right `+100`)
  - `y`: Integer `-100..100` (down `-100` to up `+100`)
- **`imu`** (Object, optional): Enables the hardware-validated 30-byte live motion carrier (orientation quaternion + Q16.16 acceleration).
  - `quaternion`: `{"w": 1.0, "x": 0.0, "y": 0.0, "z": 0.0}`
  - `accel`: `{"x": 0.0, "y": 0.0, "z": 1.0}` (in $g$)
  - `tick800` (Integer, optional): 800 Hz timestamp (`0..4095`; when `0` or omitted, generated monotonically by the runtime from send intervals)
  - `elapsedTicks` (Integer, optional): Elapsed ticks since previous frame (`0..15`)
- **`leaseMs`** (Integer | null): Integer from `50..600`, or omitted/`null` (indefinite).
- **`source`** (String): Caller identifier for diagnostics (default `"api"`).

### 3.2 Input Lease Behavior
Following `gamepad_input_lease_v1`, Input Lease prevents stuck inputs if a client disconnects or crashes:

1. When a non-neutral input is submitted with `leaseMs` (`50..600`), the core Lease Worker schedules a deadline at `now + leaseMs`.
2. If no subsequent input arrives before the deadline, the core automatically sends a neutral report to Switch 2 and increments `expirationCount`.
3. **Any subsequent input** (either a new non-neutral input or an explicit neutral input) immediately replaces or cancels the previous Lease.
4. Out-of-range `leaseMs` values (< 50, > 600, or non-integer) are rejected with `400 INVALID_LEASE_MS`.

### 3.3 Input Coalescing & Minimum Press Duration
`switch2con` maintains a single pending input report buffer (`last_input_value`): while a BLE GATT notification is awaiting transmission (`att_server_request_to_send_notification`), newly submitted REST/WebSocket updates overwrite that pending state (latest-wins coalescing) instead of queuing every intermediate frame.

- **Measured BLE send rate**: On the verified TP-Link UB500 + Switch 2 setup at a `5 ms` connection interval (LE 2M PHY + `251 B` DLE with the Realtek unfragmented LE ACL patch), streaming `120,000` WebSocket frames over `600 s` (`200 Hz`) delivered `110,618` GATT notifications (`184.4 Hz` avg, `~5.4 ms` per notification, `1.00` ACL pkt/notify; pre-patch was `62.4 Hz` / `~16.0 ms`).
- **Short-pulse caveat**: A button press followed by neutral (or another state) within `< ~5–6 ms` (or `< ~16 ms` on controllers that fragment 63-byte reports at `27 B`) can be overwritten before transmission and never reach the console.
- **Recommended press duration**: Hold discrete button presses for at least `30–50 ms` (or `50–100 ms` for reliable recognition in 60 fps games; `switch2con press` defaults to `100 ms`).

---

## 4. WebSocket Stream Specification

### 4.1 High-Frequency Input Stream: `WS /ws/v1/input`
Low-latency continuous input endpoint designed for the 5 ms connection interval (gamepad bridging, real-time bots, etc.). Updates submitted faster than the active BLE GATT notification cadence are latest-wins coalesced (see Section 3.3).

- **Query parameters**:
  - `neutralOnClose=true|false` (default `true`): Automatically submits a neutral input as soon as this WebSocket closes.
- **Text frame (JSON) format**:
```json
// Client -> Server
{
  "type": "input",
  "seq": 101,
  "ack": true,
  "source": "ws-client",
  "leaseMs": 150,
  "buttons": { "A": true },
  "leftStick": { "x": 0, "y": 100 }
}

// Server -> Client (when ack == true)
{
  "type": "ack",
  "ok": true,
  "seq": 101,
  "rumble": { "sequence": 18, "leftMotor": 0.0, "rightMotor": 0.0 }
}
```
- **Binary frame format (optional / ultra-low overhead)**:
  - Accepts fixed 16-byte binary frames (`0x01` header, `uint32 buttons`, `int16 lx, ly, rx, ry`, `uint16 lease_ms`, `uint8 flags`) on the same WebSocket connection.

### 4.2 State & HD Rumble 2 Event Stream: `WS /ws/v1/events`
Pushes connection state transitions and all HD Rumble 2 events in real time from the core FIFO (rumble arrives in ~5 ms bursts, so use this stream rather than polling).

- **Query parameters**: `topics=state,rumble` (comma-separated, defaults to both)
- **Example messages**:
```json
// State transition event
{
  "type": "state",
  "state": "connected",
  "inputReady": true,
  "peerAddress": "02:00:00:00:00:02",
  "actualIntervalMs": 5.0
}

// HD Rumble 2 batch event (drained from FIFO in batches of up to 64)
{
  "type": "rumble",
  "epoch": 2,
  "overflowCount": 0,
  "events": [
    {
      "sequence": 19,
      "timestampUs": 4521800,
      "leftMotor": 0.72,
      "rightMotor": 0.35
    }
  ]
}
```

---

## 5. Auxiliary CLI (`switch2con`) Reference

`switch2con.exe` runs as the resident server under the `serve` subcommand, and acts as a lightweight client to the resident server for all other subcommands.

### 5.1 Global Options
- `--server <url>`: Target server URL (default: `SWITCH2CON_SERVER` env var or `http://127.0.0.1:8720`)
- `--json`: Print raw JSON output to stdout (for scripting)
- `--timeout <sec>`: API / wait timeout in seconds (default `30`)

### 5.2 Subcommands

| Subcommand | Description |
| --- | --- |
| `switch2con serve [options]` | Start the resident server.<br>`--host 127.0.0.1` `--port 8720` `--firmware-dir <dir>` `--tlv-dir <dir>` `--log-path <path>` `--open` |
| `switch2con pair [--wait]` | Start initial pairing (`POST /api/v1/pair`). `--wait` blocks until `inputReady` |
| `switch2con connect [--wake] [--wake-delay-ms <ms>] [--wait]` | Start advertising using saved bonding data (`POST /api/v1/connect`) |
| `switch2con wake [--wait]` | Immediately send a `0x81` Wake advertisement to wake Switch 2 (`POST /api/v1/wake`) |
| `switch2con disconnect` | Drop BLE link and stop advertising, entering `paused` (`POST /api/v1/disconnect`) |
| `switch2con unpair` | Drop BLE link, stop advertising, and delete saved pairing keys (`POST /api/v1/unpair`) |
| `switch2con status` | Show current connection state, interval, and Input Lease status |
| `switch2con diagnostics` | Show ACL counters, `aclRxStallCount`, `recentEvents`, etc. |
| `switch2con press <buttons...> [--ms <duration>] [--lease-ms <ms>]` | Press specified buttons (e.g., `press a`, `press l r`, `press c`) and return to neutral after `--ms` (default `100`), with optional `--lease-ms` fail-safe |
| `switch2con stick <left\|right> <x> <y> [--ms <duration>]` | Tilt stick to (`-100..100`) and return to neutral after `--ms` (default `300`) |
| `switch2con neutral` | Immediately return all inputs to neutral |
| `switch2con rumble [--watch]` | Show current rumble snapshot, or stream live events via `/ws/v1/events` with `--watch` |
| `switch2con gui` | Open the built-in test Web GUI in the default browser |
| `switch2con shutdown` | Cleanly shut down the resident server (`POST /api/v1/shutdown`) |

### 5.3 Quick Start (Setup & Verification)
```powershell
# 1. (First time only) Replace USB Bluetooth dongle driver with WinUSB using Zadig
# 2. Download and verify Realtek firmware
.\scripts\setup-realtek-firmware.ps1 -DestinationDirectory .\firmware

# 3. Terminal A: Start resident server
.\switch2con.exe serve --firmware-dir .\firmware --tlv-dir .\data\tlv --log-path .\logs\btstack.log

# 4. Terminal B: Test via auxiliary CLI
#    Run while Switch 2 is on the "Change Grip/Order" screen
.\switch2con.exe pair --wait
.\switch2con.exe press a --ms 120
.\switch2con.exe stick left 100 0 --ms 500

# 5. Temporary disconnect -> Wake-up test
.\switch2con.exe disconnect
# (Put Switch 2 into sleep mode)
.\switch2con.exe wake --wait
.\switch2con.exe press home --ms 100
```

---

## 6. Multi-Language Examples

### 6.1 curl (REST button press)
```bash
curl -s -X POST http://127.0.0.1:8720/api/v1/input \
  -H "Content-Type: application/json" \
  -d '{"buttons":{"A":true},"leaseMs":150}'
```

### 6.2 Python (`requests` + `websockets`)
```python
import asyncio, json, requests, websockets

BASE = "http://127.0.0.1:8720"
requests.post(f"{BASE}/api/v1/connect", json={"wakeConsole": True, "waitForReady": True}).raise_for_status()

async def main():
    async with websockets.connect("ws://127.0.0.1:8720/ws/v1/input?neutralOnClose=true") as ws:
        await ws.send(json.dumps({
            "type": "input",
            "buttons": {"A": True},
            "leaseMs": 200,
        }))
        await asyncio.sleep(0.1)
        await ws.send(json.dumps({"type": "input"}))  # neutral

asyncio.run(main())
```

### 6.3 Node.js (Standard `fetch` + `WebSocket`)
```js
const base = "http://127.0.0.1:8720";
await fetch(`${base}/api/v1/wake`, {
  method: "POST",
  headers: { "Content-Type": "application/json" },
  body: JSON.stringify({ waitForReady: true }),
});

const events = new WebSocket("ws://127.0.0.1:8720/ws/v1/events?topics=rumble");
events.onmessage = (ev) => {
  const msg = JSON.parse(ev.data);
  if (msg.type === "rumble") console.log("Rumble:", msg.events);
};
```
