# switch2-ble-con

![switch2-ble-con architecture overview](./docs/assets/overview.png)

A **microcontroller-free**, pure **Nintendo Switch 2 Pro Controller (`VID=0x057E`, `PID=0x2069`)** emulation library, resident local server, and auxiliary CLI powered by a Windows PC and an off-the-shelf USB Bluetooth dongle (Zadig + WinUSB + `bluekitchen/btstack`).

> **Purpose:** The goal of this project is **not** to provide a complete, end-user controller application, but rather to provide a clean, reusable **implementation** of Switch 2 Pro Controller BLE emulation (core C library + resident HTTP/WebSocket service) that you can embed or integrate into your own software. The bundled CLI and test Web GUI are provided solely for trying out and verifying the implementation.
>
> **License Notice:** `switch2-ble-con` is published as **source-available** software for **personal, non-commercial use only**. Commercial use or redistribution for monetary gain is not permitted. See [LICENSE](./LICENSE) and [THIRD_PARTY_NOTICES.md](./THIRD_PARTY_NOTICES.md).

- **No MCU or custom hardware required**: Runs pure native Switch 2 BLE directly on a Windows PC with an off-the-shelf USB Bluetooth dongle (e.g., Realtek RTL8761BU / TP-Link UB500) via WinUSB + `bluekitchen/btstack`—no ESP32/nRF52840 board, embedded SDK, or Switch 1 Classic Bluetooth fallback needed
- **Full native Switch 2 BLE + HD Rumble 2**: Supports **Switch 2 console wake-up (`0x81`)**, **5 ms (200 Hz) connection interval**, and **real-time HD Rumble 2 reception/decoding** (rare even among MCU-based emulators)
- **Reusable, language-agnostic foundation**: Embeddable core C library (`include/switch2con.h`) and resident local server (HTTP REST + WebSocket) usable from Python / C# / Node.js / Rust / curl, handling Realtek HCI lifecycle stability in the background
- **Built-in safety & verification tools**: Prevents stuck inputs with Input Lease (`50–600 ms` automatic neutral return) and `neutralOnClose`, plus an auxiliary CLI (`switch2con pair / connect / wake / disconnect / unpair / press / stick / rumble / gui`) and a built-in test Web GUI with gamepad bridging

See the [Design Documentation (docs/README.md)](./docs/README.md) for details.

---

## Requirements

- Windows 10 / 11 (x64)
- CMake 3.20+, Visual Studio 2022/2026 (MSVC x64 C++20 toolchain), Git
- USB Bluetooth dongle (e.g., TP-Link UB500 / Realtek RTL8761BU)
- [Zadig](https://zadig.akeo.ie/) (replace the target dongle's driver with **WinUSB** on initial setup)

---

## Verified Hardware

- **Verified:** **TP-Link UB500** (Realtek RTL8761BU, USB `2357:0604` / chipset `0x8771`) on Windows 10/11 (x64) with Zadig **WinUSB** against a Nintendo Switch 2 console (pairing, `5 ms` / `200 Hz` `interval_units=4` negotiation, `0x81` sleep-wake with screen-on confirmation, and `10-minute (600 s)` sustained input streaming at `184.4 Hz` effective GATT notify / `1.0` ACL pkt per notify over LE 2M PHY + `251 B` DLE, `0` errors, `0` disconnects; HD Rumble 2 and live IMU logs pending). See [docs/verified-behavior.md](./docs/verified-behavior.md) and [docs/verified/tp-link-ub500-rtl8761bu.md](./docs/verified/tp-link-ub500-rtl8761bu.md).
- **Unverified:** **Other USB Bluetooth dongles and chipsets have not been verified yet.** Adapters whose firmware rejects the 5 ms (`interval_units=4`) connection interval or lacks LE 2M PHY support may fail to connect or maintain stability.

---

## Build Instructions

```powershell
cmake --preset release
cmake --build --preset release --config Release
ctest --test-dir build -C Release --output-on-failure
```

The build output is generated at `build\Release\switch2con.exe` (pass `-DSWITCH2CON_BUILD_SHARED=ON` to also build `switch2con.dll`).

---

## USB Bluetooth Dongle Setup (Zadig / WinUSB)

Because `bluekitchen/btstack` talks directly to the Bluetooth controller over USB (`hci_transport_h2_winusb`), the target USB Bluetooth dongle must use the **WinUSB** driver instead of the default Windows Bluetooth driver. You only need to do this once per USB port/dongle.

> **Warning:** Use a dedicated USB Bluetooth dongle and **do not** replace the driver of your PC's built-in Bluetooth adapter (e.g., Intel / MediaTek / Qualcomm onboard wireless), or Windows Bluetooth (mice, keyboards, audio) will stop working on that adapter.

1. **Plug in your USB Bluetooth dongle** (e.g., TP-Link UB500 or a Realtek RTL8761BU dongle).
2. Download and run **[Zadig](https://zadig.akeo.ie/)** as Administrator.
3. In Zadig's top menu, click **Options** and enable **List All Devices** (uncheck *Ignore Hubs or Composite Parents* only if your device does not appear, though standard dongles appear with *List All Devices*).
4. Open the main **device dropdown** and select your USB Bluetooth dongle (for example, `TP-Link Bluetooth USB Adapter` or `Realtek Bluetooth 5.x Radio`).
   - Verify the **USB ID** shown below the dropdown matches your dongle—for example:
     - TP-Link UB500: `2357:0604`
     - Generic Realtek RTL8761BU: `0BDA:8771` (or another RTL8761B/BU PID)
   - Verify the current driver on the left side of the arrow (typically `BTHUSB` or `rtkbtfilter`).
5. On the **right side of the green arrow**, use the up/down arrows to select **`WinUSB`** (e.g., `WinUSB (v6.1.7600.16385)`).
6. Click **Replace Driver** (or **Install Driver**) and confirm the prompt. Wait until Zadig reports *"The driver was installed successfully."*
7. **Verify in Device Manager**:
   - Open **Device Manager** (`devmgmt.msc`).
   - Your dongle should no longer appear under **Bluetooth**; instead, it should appear under **Universal Serial Bus devices** (with **WinUSB** in *Properties → Driver → Driver Details*).
   - Note that while WinUSB is active, Windows itself will not use that dongle for standard Windows Bluetooth pairings—only `switch2con` (via BTstack) controls it.

### Reverting to the Default Windows Bluetooth Driver

If you ever want to use the dongle as a normal Windows Bluetooth adapter again:
1. Open **Device Manager** → expand **Universal Serial Bus devices**.
2. Right-click your dongle → **Uninstall device**.
3. Check **Attempt to remove the driver for this device** (or *Delete the driver software for this device*) and click **Uninstall**.
4. Unplug the dongle and plug it back in (or click **Action → Scan for hardware changes**). Windows will reinstall the standard Bluetooth driver.

---

## Quick Start

```powershell
# 1. (First time only) Replace the target USB Bluetooth dongle driver with WinUSB using Zadig
#    See "USB Bluetooth Dongle Setup (Zadig / WinUSB)" above for step-by-step instructions.
# 2. Download and SHA256-verify Realtek RTL8761BU firmware
.\scripts\setup-realtek-firmware.ps1 -DestinationDirectory .\build\Release\data\firmware

# 3. Terminal A: Start the resident server (default http://127.0.0.1:8720)
#    --open automatically launches the test Web GUI in your default browser
#    (or double-click start-demo-gui.bat in File Explorer)
.\start-demo-gui.bat
# Or launch directly via CLI:
# .\build\Release\switch2con.exe serve --open

# (Optional) If the server is already running, open the Web GUI with:
.\build\Release\switch2con.exe gui

# 4. Terminal B: Initial pairing and input test via auxiliary CLI
#    Run while Switch 2 is on the "Change Grip/Order" screen
.\build\Release\switch2con.exe pair --wait
.\build\Release\switch2con.exe press a --ms 120
.\build\Release\switch2con.exe stick left 100 0 --ms 300

# 5. Temporary disconnect & console wake-up
.\build\Release\switch2con.exe disconnect
.\build\Release\switch2con.exe wake --wait

# 6. Real-time HD Rumble 2 monitoring
.\build\Release\switch2con.exe rumble --watch
```

> **Test Web GUI (`http://127.0.0.1:8720/`)** lets you try all CLI commands (`pair` / `connect` / `wake` / `disconnect` / `unpair` / `status` / `diagnostics` / `press` / `stick` / `neutral` / `rumble` / `shutdown`) and select any connected PC gamepad from a dropdown menu to stream its inputs to Switch 2 in real time.

---

## Troubleshooting

- **Switch 2 disconnects immediately after connecting**: If repeated pairing attempts put the Switch 2 console into a state where controllers disconnect immediately after connection, entering sleep mode does not clear it. Hold the Power button on the console, choose **Power Options → Turn Off** for a full shutdown, and power it back on.
- **Bluetooth dongle compatibility**: Pure Switch 2 BLE requires hardware/firmware that supports LE 2M PHY and accepts the non-standard 5 ms (`interval = 4`) connection interval (verified with Realtek RTL8761BU / TP-Link UB500 via Zadig WinUSB). Other generic USB Bluetooth chipsets may silently reject intervals below 7.5 ms in controller firmware.

---

## Documentation

- [docs/README.md](./docs/README.md) — Overview & scope
- [docs/architecture.md](./docs/architecture.md) — Architecture, C ABI, and state transitions
- [docs/protocol.md](./docs/protocol.md) — Switch 2 BLE protocol specification
- [docs/api-and-cli.md](./docs/api-and-cli.md) — HTTP REST / WebSocket API & auxiliary CLI specification
- [docs/verified-behavior.md](./docs/verified-behavior.md) — Verified real-hardware logs per device (interval transitions, wake reconnect, 200 Hz counts)

---

## License & Distribution

- `switch2-ble-con` is licensed for **personal, non-commercial use only** (see [LICENSE](./LICENSE)). Commercial use or redistribution for monetary gain is not permitted.
- This repository is published as **source code only** — no pre-built binaries or firmware blobs are distributed.
- The underlying BLE stack (`bluekitchen/btstack`) is also licensed for **non-commercial use only**, and the Realtek dongle firmware (`rtl8761bu_fw` / `rtl8761bu_config`) is downloaded separately by the user at setup/runtime under `LICENCE.rtlwifi_firmware.txt`. See [THIRD_PARTY_NOTICES.md](./THIRD_PARTY_NOTICES.md) for full details.
- Third-party portions identified in THIRD_PARTY_NOTICES.md remain under their own licenses; the non-commercial terms in LICENSE apply to the original code of this project.

---

## Acknowledgments

This implementation relies on Nintendo Switch 2 BLE protocol research and reference work by the community:

- **ndeadly** — [ndeadly/switch2_controller_research](https://github.com/ndeadly/switch2_controller_research) (Nintendo Switch 2 controller BLE GATT, pairing, memory layout, and report format research)
- **espp** — [esp-cpp/espp](https://github.com/esp-cpp/espp) (`espp::Switch2Pro`, Switch 2 Pro Controller BLE reference implementation)
- **zhantss** — [zhantss/ESP32-BLE5-NSController-Emulator](https://github.com/zhantss/ESP32-BLE5-NSController-Emulator) (MIT; Switch 2 Pro Controller virtual SPI flash layout and data)
- **notsosaelin** — [notsosaelin/PicoSwitch2](https://github.com/notsosaelin/PicoSwitch2) (Apache-2.0; 30-byte Switch 2 live motion carrier encoding)

---

## Disclaimer & Trademarks

- This is an **unofficial, independent** project and is **not affiliated with, endorsed by, or sponsored by Nintendo Co., Ltd.**
- All trademarks, service marks, and product names—including *Nintendo*, *Nintendo Switch*, *Nintendo Switch 2*, *Pro Controller*, *Bluetooth*, *Windows*, *Realtek*, and *TP-Link*—are the property of their respective owners and are used solely for identification and interoperability purposes.
