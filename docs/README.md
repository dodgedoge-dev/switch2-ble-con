# switch2-ble-con Design Documentation

`switch2-ble-con` provides a standalone, minimal **pure Nintendo Switch 2 Pro Controller (`VID=0x057E`, `PID=0x2069`) emulation core** so other applications and languages can reuse it as a C library or local resident service.

## Features

- **Microcontroller-free**: Runs on a Windows PC with an off-the-shelf USB Bluetooth dongle (e.g., RTL8761BU with Zadig WinUSB driver) and `bluekitchen/btstack`, without external MCUs like ESP32 or RP2040.
- **Pure Switch 2 Controller**: Implements Switch 2's native BLE GATT, pseudo-OOB pairing, 5 ms connection interval, wake-up advertising (`0x81`), and HD Rumble 2 rather than Switch 1 compatibility mode.
- **Resident Server + Auxiliary CLI**: A single binary `switch2con.exe` manages the USB dongle and Realtek HCI lifecycle in the background, exposing language-agnostic HTTP REST and WebSocket APIs along with an auxiliary CLI and built-in test Web GUI.
- **Built-in Safety & Feedback**: Includes automatic neutral return via Input Lease (`50–600 ms`) and real-time HD Rumble 2 streaming.

## Scope & Non-Goals

| Category | Details |
| --- | --- |
| **In Scope** | - Switch 2 Pro Controller (`057E:2069`) BLE peripheral emulation<br>- Initial pairing (custom GATT `0x15` auth, LTK derivation, TLV persistence) and saved reconnection<br>- Switch 2 console wake-up (`0x0553` + wake byte `0x81` advertising)<br>- 63-byte Input Report transmission (5 ms connection interval)<br>- 42-byte HD Rumble 2 reception and FIFO streaming<br>- Input Lease (`50–600 ms` automatic neutral return)<br>- Windows BTstack + WinUSB (Realtek RTL8761BU) control and HCI diagnostics<br>- Resident local server (HTTP REST + WebSocket), auxiliary CLI, and built-in test Web GUI |
| **Out of Scope** | - WPF / WebView2 desktop shell and Blockly macro editor<br>- Macro execution engine (Python runtime / `.nxm` runner)<br>- Video capture, OCR, and audio (Virtual Audio Cable)<br>- Game-specific automation logic |

## Documentation Index

| File | Description |
| --- | --- |
| [architecture.md](./architecture.md) | Overall architecture, layering, dependencies, C ABI, state transitions, key design decisions, and test plan |
| [protocol.md](./protocol.md) | Switch 2 Pro Controller BLE protocol specification (advertising, wake-up, fixed GATT DB, LTK derivation, virtual flash, input/rumble formats, Realtek/WinUSB constraints) |
| [api-and-cli.md](./api-and-cli.md) | Resident server (HTTP REST / WebSocket) API specification, Input Lease behavior, auxiliary CLI subcommands, and multi-language examples |
| [verified-behavior.md](./verified-behavior.md) | Verified real-hardware behavior matrix and per-device `btstack.log` captures (connection interval transitions, wake-up reconnection, and 200 Hz notification/ACL counts) |
