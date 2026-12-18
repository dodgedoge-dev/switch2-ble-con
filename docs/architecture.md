# System Architecture Design

## 1. Design Principles & Assumptions

### 1.1 Why "Pure Switch 2 Controller"?
Although the Nintendo Switch 2 is backward-compatible with original Switch-generation controllers (Classic Bluetooth HID), the legacy compatibility mode cannot **wake the Switch 2 console from sleep** or handle Switch 2-specific features such as the **5 ms connection interval** and **HD Rumble 2**.  
This project directly emulates the proprietary BLE Peripheral protocol used by the Switch 2 Pro Controller (`VID=0x057E`, `PID=0x2069`).

### 1.2 Why Windows Standard Bluetooth (WinRT) Cannot Be Used
Windows' built-in Bluetooth stack (`GattServiceProvider` / `BluetoothLEAdvertisementPublisher`) has the following limitations that prevent it from meeting Switch 2 controller requirements:

| Requirement | Switch 2 Console Expectation | WinRT API Limitation | Solution in This Project |
| --- | --- | --- | --- |
| **R1 Raw Advertising** | `ADV_IND` using a Public Address with Manufacturer Data `0x0553` carrying the Wake byte (`0x81`) and peer `BD_ADDR` | Cannot freely configure connectable advertisement Manufacturer Data or address types | Send raw HCI commands via Zadig (WinUSB) + BTstack |
| **R2 Fixed GATT Handles** | Proprietary services placed starting at `0x0001`, with GAP/GATT (`0x1800`/`0x1801`) placed afterward (`Input=0x000e`, `Cmd=0x0016`, etc.) | OS GAP/GATT is always placed first; applications cannot specify handles | Construct exact hardware-matching handles via `att_db_util_set_next_handle` |
| **R3 Custom LTK Injection** | Use the LTK derived via GATT command `0x15` for LE link encryption on reconnect | No public API to bypass OS SMP and inject an arbitrary LTK | Supply custom LTK via `sm_register_ltk_callback` and TLV persistence |
| **R4 5 ms Connection Interval** | Accept/update to `4 units` (`5.0 ms`, below the standard BLE minimum of `7.5 ms`) requested by Switch 2 | Peripheral side cannot control connection interval parameters | Specify `4 units` via `gap_set_connection_parameter_range` and connection update requests |

### 1.3 Why "Microcontroller-Free + Resident Local Server + Auxiliary CLI"?
1. **No MCU required**: Unlike many existing public implementations (such as ESP32 + custom NimBLE), this works simply by replacing the driver of an off-the-shelf USB Bluetooth dongle (e.g., RTL8761BU) on a PC with WinUSB via Zadig.
2. **Solving exclusive USB dongle ownership**: HCI control over WinUSB gives a single process exclusive access to the USB device. A resident server (daemon) holds the dongle once and exposes HTTP REST / WebSocket APIs so multiple languages and tools can use it without contention.
3. **Absorbing Realtek HCI lifecycle constraints**: RTL8761BU firmware does not reliably support HCI re-initialization (OFF -> ON) within the same process. The resident server keeps HCI and the Run Loop alive for the lifetime of the process and toggles between `pause` (disconnect/stop advertising) and `resume` (restart advertising), **preserving the Switch 2 link and Realtek state even when client applications restart or hot-reload repeatedly**.
4. **Language-agnostic & easy verification**: Any language (Python, C#, Node.js, Rust, Go, etc.) can connect to the resident server over HTTP/WebSocket, and invoking the same binary as an auxiliary CLI (`switch2con pair`, `switch2con press a`, etc.) lets you verify connectivity immediately with a single command.

---

## 2. Layer Architecture

The core layer (C++20 + C ABI), resident server layer, and auxiliary CLI layer are cleanly separated and built from a single CMake project into the **core library (`switch2con_core`)** and the **unified binary (`switch2con.exe`)**.

```mermaid
flowchart TD
    Apps["Client Apps (Python / C# / Node.js / Rust / curl)"]
    CLI["Auxiliary CLI (switch2con pair / press / wake / rumble)"]

    subgraph Daemon["switch2con.exe serve (127.0.0.1:8720)"]
        HTTP["HTTP REST API (/api/v1/*)"]
        WS["WebSocket Hub (/ws/v1/input, /ws/v1/events)"]
        Mgr["Session & Event Manager"]
    end

    subgraph Core["switch2con_core (C ABI: include/switch2con.h)"]
        Lease["Input Lease Worker (50-600ms auto-neutral)"]
        Codec["NS2 Pro2 Codec & Report (GATT 0x15, Flash, 63B Input, 42B Rumble)"]
        RumbleQ["HD Rumble 2 FIFO (512 events, epoch/overflow)"]
        Runtime["BTstack NS2 Runtime (HCI, ATT DB, SM LTK, TLV, Wake)"]
    end

    BT["bluekitchen/btstack (HCI over WinUSB)"]
    Dongle["USB Bluetooth Dongle (RTL8761BU + Zadig WinUSB)"]
    Switch2["Nintendo Switch 2 Console (BLE Peripheral Link, 5ms)"]

    Apps -->|"HTTP REST / WebSocket"| HTTP
    Apps -->|"HTTP REST / WebSocket"| WS
    CLI -->|"WinHTTP / WS Client"| HTTP
    CLI -->|"WinHTTP / WS Client"| WS
    HTTP --> Mgr
    WS --> Mgr
    Mgr -->|"C ABI / C++ API"| Lease
    Mgr -->|"C ABI / C++ API"| RumbleQ
    Lease --> Runtime
    Runtime --> Codec
    Runtime --> RumbleQ
    Runtime --> BT
    BT --> Dongle
    Dongle <-->|"BLE 2.4GHz"| Switch2
```

### Responsibilities of Each Layer
- **Layer 1: `switch2con_core` (Static/Shared Library + `include/switch2con.h`)**
  - Switch 2 Pro Controller protocol (advertising, wake, GATT DB, pseudo-OOB pairing, virtual Flash, 63-byte input report packing, 30-byte live IMU encoding, 42-byte HD Rumble 2 decoding).
  - Windows BTstack + WinUSB runtime, Realtek FW initialization, TLV persistence, and diagnostic logging (`hci_dump`).
  - Input Lease timer and HD Rumble 2 FIFO.
  - Self-contained via `switch2con.h` for embedding directly from C/C++ or `ctypes`.
- **Layer 2: `switch2con` Resident Server (`switch2con.exe serve`)**
  - Listens on `127.0.0.1:8720` (configurable) serving both HTTP REST and WebSocket on the same port.
  - Manages session lifecycle (start, connect, wake, disconnect, shutdown), high-frequency WebSocket inputs, and real-time broadcasting of connection state changes and HD Rumble 2 events.
- **Layer 3: `switch2con` Auxiliary CLI (`switch2con.exe <subcommand>`)**
  - Thin HTTP / WebSocket client connecting to the resident server.
  - Because the CLI itself never opens the USB dongle directly, one-shot commands can be run freely while the server is running.

---

## 3. Directory & Module Structure

```text
switch2-ble-con/
├── README.md                          # Quick start, build, and usage instructions
├── LICENSE                            # Non-commercial license
├── THIRD_PARTY_NOTICES.md             # Third-party dependency licenses and notices
├── CMakeLists.txt                     # Root build definition (btstack_winusb, switch2con_protocol, switch2con_core, switch2con_server, switch2con, tests)
├── CMakePresets.json                  # Windows x64 Release/Debug build presets
├── cmake/
│   └── FetchDependencies.cmake        # Dependency fetching for BTstack, Asio, Crow, nlohmann/json
├── include/
│   └── switch2con.h                   # Public C ABI header (session, struct input, IMU, rumble, diagnostics)
├── src/
│   ├── core/
│   │   ├── btstack_config.h           # BTstack build config (BLE Peripheral, LE SC, logging, etc.)
│   │   ├── session_interface.h        # Core abstract interface (ISession)
│   │   ├── controller_input.h/.cpp    # Button/stick/IMU state model and JSON/binary conversion
│   │   ├── ns2_pro2_codec.h/.cpp      # GATT command handling, LTK derivation, virtual Flash, Rumble2 decoding
│   │   ├── ns2_pro2_report.h/.cpp     # 63-byte Input Report packer (buttons, sticks, 30-byte IMU)
│   │   ├── input_lease.h/.cpp         # Input Lease (50-600ms) auto-neutral watchdog thread
│   │   ├── btstack_ns2_runtime.h/.cpp # BTstack WinUSB runtime, ATT DB, ADV/Wake, TLV, diagnostics
│   │   └── switch2con_c_api.cpp       # Implementation of switch2con.h
│   ├── server/
│   │   ├── server.h/.cpp              # HTTP + WebSocket server startup and lifecycle management
│   │   ├── routes.h/.cpp              # /api/v1/* REST endpoint handlers
│   │   └── ws_hub.h/.cpp              # /ws/v1/input and /ws/v1/events hub
│   └── cli/
│       ├── main.cpp                   # Subcommand dispatcher (serve / pair / connect / press, etc.)
│       ├── http_ws_client.h/.cpp      # WinHTTP-based REST client + WebSocket client
│       └── commands.h/.cpp            # Subcommand implementations and wait/display logic
├── scripts/
│   └── setup-realtek-firmware.ps1     # Realtek RTL8761BU FW/Config fetch & SHA256 verification script
├── tests/
│   ├── mock_session.h                 # Mock ISession implementation for testing
│   ├── test_ns2_pro2_codec.cpp        # Unit tests for LTK derivation, virtual Flash, 0x21 prefix, feature select, Rumble2
│   ├── test_ns2_pro2_report.cpp       # Unit tests for 63-byte Input Report packing, C/GL/GR, and 30-byte IMU
│   ├── test_input_lease.cpp           # Unit tests for Lease expiration, overwrite, and neutral cancellation
│   └── test_server_api.cpp            # HTTP / WebSocket integration tests using mock session
├── examples/
│   ├── python/basic_demo.py           # Python usage example
│   └── node/basic_demo.mjs            # Node.js usage example
└── docs/
    ├── README.md
    ├── architecture.md
    ├── protocol.md
    └── api-and-cli.md
```

---

## 4. Tech Stack & Dependencies

Designed to be self-contained in C++20 / CMake for reproducible source builds (producing a single standalone binary/DLL with no external runtime required).

| Purpose | Selected Library / API | License | Acquisition / Notes |
| --- | --- | --- | --- |
| **Language & Build** | C++20 / C11, CMake 3.20+, MSVC (x64) | - | Windows 10/11 x64 native build |
| **BLE Stack** | `bluekitchen/btstack` | BlueKitchen License (Non-Commercial) | CMake `FetchContent` (pinned to tested commit `330e195362752c93fde6b1d2a2310c8128d95369`, patched for `setup_packet.Length` in `hci_transport_h2_winusb.c`) |
| **HTTP + WebSocket Server** | `CrowCpp/Crow` + standalone `Asio` | BSD-3-Clause / BSL-1.0 | Header-only server providing HTTP REST and WebSocket on a single port |
| **JSON Parser** | `nlohmann/json` | MIT | CMake `FetchContent`; used for API and CLI JSON handling |
| **AES-128-ECB Crypto** | Windows `BCrypt` (`bcrypt.lib`) | OS Built-in | Used for GATT `0x15/0x02` challenge response (no OpenSSL dependency needed) |
| **USB Communication** | Windows `WinUSB` / `SetupAPI` (`winusb.lib`, `setupapi.lib`) | OS Built-in | Used by BTstack `hci_transport_h2_winusb.c` |
| **CLI Client Comm** | Windows `WinHTTP` (`winhttp.lib`) | OS Built-in | Used for auxiliary CLI HTTP requests and `WinHttpWebSocket*` for `rumble --watch` |

---

## 5. Core C ABI Overview (`include/switch2con.h`)

A clean C API that eliminates environment variable dependencies and supports struct-based high-speed input, optional live IMU data, and explicit `wake` control.

### 5.1 Initialization Options & Input Structures
- **`s2c_options`**:
  - `firmware_dir` (required): Directory containing `rtl8761bu_fw` and `rtl8761bu_config`. Validated for existence and non-zero size at `create`/`start`; returns an error immediately if missing.
  - `tlv_dir` (required or defaulted): Directory for pairing data (`switch2con_<MAC>.tlv`).
  - `log_path` (optional): Output file path for `hci_dump` + state transition logs (`NULL` disables file output).
  - `allow_pairing`: When `1`, deletes existing pairing entries and waits for fresh pairing.
  - `wake_console`: When `1`, broadcasts a `0x81` Wake advertisement upon starting advertising or after `wake_delay_ms`.
  - `wake_delay_ms`: Delay (ms) before automatically sending the Wake advertisement (default `10000`, `0` for immediate).
- **`s2c_input` (binary struct)**:
  - `uint32_t buttons`: Bitmask (`A`, `B`, `X`, `Y`, `L`, `R`, `ZL`, `ZR`, `PLUS`, `MINUS`, `HOME`, `CAPTURE`, `L_STICK_PRESS`, `R_STICK_PRESS`, `DPAD_UP/DOWN/LEFT/RIGHT`, `GR`, `GL`, `C`).
  - `int16_t lx, ly, rx, ry`: `-100..100` (converted internally to 12-bit `0..4095`).
  - `int32_t lease_ms`: `0` (indefinite) or `50..600` (automatic neutral-return timeout).
  - **Goal**: Avoid per-frame JSON serialization/parsing in the core layer during high-frequency WebSocket input, keeping JSON parsing isolated to the server layer.
- **`s2c_imu` (optional binary struct for `s2c_submit_input_ex`)**:
  - `int enabled`: Set non-zero to encode the 30-byte live motion carrier (`0x1E`).
  - `float qw, qx, qy, qz`: Orientation quaternion.
  - `float accel_x, accel_y, accel_z`: Acceleration in $g$.
  - `uint16_t tick800`, `uint8_t elapsed_ticks`: 800 Hz tick timing (`0` auto-generates monotonically in the runtime).

### 5.2 Key API Functions
```c
typedef struct s2c_session* s2c_session_t;

int s2c_create(const s2c_options* options, s2c_session_t* out_session);
int s2c_start(s2c_session_t session);
int s2c_pause(s2c_session_t session);
int s2c_resume(s2c_session_t session, int allow_pairing, int wake_console, int wake_delay_ms);
int s2c_wake(s2c_session_t session); // Immediately broadcast 0x81 Wake advertisement while waiting
int s2c_unpair(s2c_session_t session); // Disconnect and delete saved pairing keys (TLV)
int s2c_stop(s2c_session_t session);
void s2c_destroy(s2c_session_t session);

int s2c_submit_input(s2c_session_t session, const s2c_input* input, const char* source);
int s2c_submit_input_ex(s2c_session_t session, const s2c_input* input, const s2c_imu* imu, const char* source);
int s2c_neutralize(s2c_session_t session);

int s2c_get_status_json(s2c_session_t session, char* buf, int buf_len);
int s2c_get_diagnostics_json(s2c_session_t session, char* buf, int buf_len);
int s2c_wait_rumble_events(s2c_session_t session, s2c_rumble_event* out_events, int capacity, int timeout_ms, int* out_count);
int s2c_get_last_error(s2c_session_t session, char* buf, int buf_len);
```

---

## 6. Session State Transitions & HCI Lifecycle

```mermaid
stateDiagram-v2
    [*] --> stopped: "create()"
    stopped --> initializing: "start()"
    initializing --> advertising: "BTstack HCI_STATE_WORKING"
    initializing --> error: "FW missing / WinUSB open failed"

    advertising --> wake_up: "wake() or wakeDelayMs elapsed"
    wake_up --> advertising: "ADV_IND with 0x81 configured"

    advertising --> le_connected: "LE connection complete"
    wake_up --> le_connected: "LE connection complete"
    le_connected --> connected: "Input CCCD enabled + 0x18/0x01 notify ack"

    connected --> advertising: "Unexpected disconnect (re-advertise)"
    le_connected --> advertising: "Unexpected disconnect (re-advertise)"

    advertising --> paused: "pause() / API disconnect"
    le_connected --> paused: "pause() / API disconnect"
    connected --> paused: "pause() / API disconnect"

    paused --> advertising: "resume()"
    paused --> stopped: "stop() / daemon shutdown"
    advertising --> stopped: "stop() / daemon shutdown"
    connected --> stopped: "stop() / daemon shutdown"
    error --> stopped: "stop() / destroy()"
```

### Key Lifecycle Design Points
- **`disconnect` transitions to `paused` (HCI stays alive)**: Calling `/disconnect` runs `s2c_pause`, which only drops the BLE link, stops advertising, and clears timers. HCI power and the BTstack Run Loop remain running, so a subsequent `/connect` or `/wake` immediately calls `s2c_resume` without re-uploading Realtek firmware.
- **Full teardown only on `shutdown`**: `HCI_POWER_OFF` and Run Loop termination (`s2c_stop` + `s2c_destroy`) happen only when the server exits (`SIGINT`/`SIGTERM` or `POST /api/v1/shutdown`).
- **Strict `connected` gating**: An established LE link (`le_connected`) alone does not mark the controller ready for input; it transitions to `inputReady=true` / `connected` only after **Input CCCD is enabled and the final startup command `0x18/0x01` response is sent via `att_server_notify` within the same connection epoch**.

---

## 7. Key Design Improvements

1. **No hardcoded build-time paths or implicit environment variables**
   - Configuration is passed explicitly via `s2c_options` and CLI flags (`--firmware-dir`, `--tlv-dir`, `--log-path`), maximizing binary portability.
2. **Fail-fast on missing Realtek firmware**
   - Checks `rtl8761bu_fw` and `rtl8761bu_config` existence and minimum size prior to startup and transitions cleanly to `initializing -> error` with a clear message instead of hanging in an unconnectable `advertising` state.
3. **Explicit, immediate `wake` operation**
   - In addition to delayed automatic wake, `POST /api/v1/wake` (`switch2con wake`) immediately sends a `0x81` Wake advertisement on demand.
4. **Focused scope without application-specific coupling**
   - Excludes GUI shell, macro engine, or capture dependencies; focuses strictly on controller input, Input Lease, HD Rumble 2, and BTstack diagnostics.
5. **Built-in HCI diagnostics**
   - Retains `hci_dump` rotating logs (8 MB), ACL packet counters (`aclInCount`, `aclOutCount`, `connectionAclInCount`), and `aclRxStallCount` (detects connections lasting ≥ 500 ms with 0 received ACL packets), exposed via `GET /api/v1/diagnostics`.
6. **Transport abstraction headroom**
   - Protocol logic (`ns2_pro2_codec` / `ns2_pro2_report`) is decoupled from BTstack so alternative transports (such as Zadig-free H4 UART on nRF52840 or other OS backends) can be added cleanly behind `btstack_ns2_runtime`.

---

## 8. Requirements, Setup, Security & Test Plan

### 8.1 Environment & Setup
- **OS**: Windows 10 / 11 (x64)
- **Bluetooth Adapter**: Realtek RTL8761BU USB dongle (e.g., TP-Link UB500 `VID=2357`, `PID=0604`)
- **Driver Setup**: Replace the target dongle's driver with **WinUSB** using [Zadig](https://zadig.akeo.ie/) (one-time setup).
- **Realtek Firmware**: Run `scripts/setup-realtek-firmware.ps1` to download and SHA256-verify `rtl8761bu_fw` / `rtl8761bu_config` from `linux-firmware` (tag `20260221`).

### 8.2 Security & Safety
- Server binds to **`127.0.0.1` (loopback only)** by default so it is never exposed on the LAN unless explicitly configured.
- WebSocket input streams provide `neutralOnClose=true` and Input Lease (`leaseMs`) as a dual fail-safe against stuck inputs if a client disconnects or crashes.

### 8.3 Test Plan
1. **Hardware-free unit & integration tests (CI-ready)**
   - `test_ns2_pro2_codec`: `0x21` prefix stripping, virtual Flash boundary reads, `0x15` pairing sequence with `kLtkKeyB1` XOR + AES-128-ECB, `0x0c` feature tracking, `0x01/0x0c` NFC probe, `0x18/0x01` response, and 42-byte HD Rumble 2 amplitude decoding.
   - `test_ns2_pro2_report`: Button bit positions (including `GR`/`GL`/`C`), `-100..100` to 12-bit stick packing, power byte, feature flags (`0x38`/`0x30`), and 30-byte live IMU encoding.
   - `test_input_lease`: `50–600 ms` bounds validation, auto-neutral notification on expiration, and lease overwrite/cancellation on subsequent input or explicit neutral.
   - `test_server_api`: Full REST endpoint and WebSocket (`/ws/v1/input`, `/ws/v1/events`, `neutralOnClose`) verification using a mocked `ISession`.
2. **Real-hardware acceptance checklist (Nintendo Switch 2 + UB500)**
   - `switch2con pair --wait`: Initial pairing on Switch 2's "Change Grip/Order" screen, `pairingLtkReady=true`, `inputReady=true`, TLV file creation.
   - `switch2con connect --wait` after server restart: Reconnection via saved TLV and verification of `4 units` (5 ms) connection interval.
   - `switch2con wake --wait` from Switch 2 sleep: Console wake-up via `0x81` Wake advertisement and reconnection.
   - `switch2con press a --ms 100`, `C`/`GL`/`GR`, and continuous WebSocket/IMU input: Confirmed input responsiveness and low-latency operation on Switch 2.
   - `switch2con rumble --watch`: Real-time `leftMotor` / `rightMotor` events emitted during in-game rumble.
