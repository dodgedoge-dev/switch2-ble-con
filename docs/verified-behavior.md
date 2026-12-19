# Verified Behavior

This page tracks **real-hardware verification results** for `switch2-ble-con` against a **Nintendo Switch 2** console. Each Bluetooth adapter / chipset has its own log document under [`docs/verified/`](./verified/) so behavior differences (such as `interval_units=4` acceptance, wake latency, and outbound notification throughput) can be compared cleanly across hardware.

---

## Verified Devices Matrix

| Device | Chipset | USB VID:PID | Driver / Transport | Pairing | 5 ms (`200 Hz`) Interval | Wake (`0x81`) Reconnect | Verified Date | Detailed Log |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| **TP-Link UB500** | Realtek RTL8761BU | `2357:0604` (`0x8771`) | Zadig WinUSB (`hci_transport_h2_winusb`) | Pass | Pass (`12 -> 4`, direct `4`; `184.4 Hz` sustained 10 min, `1.0` ACL/notify) | Pass (sleep wake confirmed: `1.99 s` adv -> LE, `+881 ms` to `connected`, screen on) | `2026-12-19` | [tp-link-ub500-rtl8761bu.md](./verified/tp-link-ub500-rtl8761bu.md) |

---

## Adding a New Device Verification Log

When validating another USB Bluetooth dongle or transport backend, create a dedicated log file per device:

- **File path & naming convention:** `docs/verified/<vendor>-<model>-<chipset>.md` (lowercase, hyphen-separated; e.g., `docs/verified/asus-usb-bt500-rtl8761b.md`).
- **Add a row** to the [Verified Devices Matrix](#verified-devices-matrix) above linking to the new file.

### Required Verification Captures

Include verbatim (sanitized) excerpts from `btstack.log` (and optionally `switch2con diagnostics` / `GET /api/v1/diagnostics`) covering:

1. **Adapter initialization & firmware/transport setup**
   - USB open (`vid_...&pid_...`), chipset identification/firmware upload (if applicable), and `hci_working`.
2. **Connection interval transitions (`15 ms -> 5 ms / 200 Hz`)**
   - Initial connection `interval_units` (e.g., `interval_units=12`), `conn_update status=0 interval_units=4`, and whether subsequent reconnects start directly at `interval_units=4`.
   - Note explicitly if the controller firmware rejects or ignores intervals below `7.5 ms` (`interval_units=6`).
3. **Wake-up (`0x81`) reconnection**
   - `wake_adv_data` containing wake byte `0x81` (AD offset 16, 0-based), `le_connected`, `ltk_request` / `ltk_callback_supplied`, and time to `input_ready` / `connected`.
   - Record the console's state prior to advertising (e.g., sleeping with screen off for N minutes vs. already awake) and visual confirmation that the console woke up.
4. **Sustained 200 Hz notification throughput & outbound ACL counts**
   - `hci_disconnected` lines showing `connection_ms`, `acl_in`, `acl_out`, and `input_notifies` for both idle baseline and an active input streaming session while `interval_units=4`.
   - Capture `inputNotifyCount` (`connectionInputNotifyCount`) and `commandNotifyCount` from `switch2con diagnostics` (`GET /api/v1/diagnostics`) or `input_notifies` before and after a timed 5 ms input stream to substantiate 200 Hz notification throughput.
5. **HD Rumble 2 reception**
   - `switch2con rumble --watch` output (`sequence` / `leftMotor` / `rightMotor`) and `diagnostics` `rumbleSequence` / `rumbleOverflowCount` during in-game vibration.

### Log Sanitization Guidelines

Before committing log excerpts:

- **Mask the last 3 octets** of local adapter and peer console Bluetooth MAC addresses (`6C:4C:BC:XX:XX:XX`, `3C:A9:AB:XX:XX:XX`), including reversed MAC bytes in `adv_data` / `wake_adv_data` (`XX XX XX AB A9 3C`) and USB serial segments (`xxxxxxxxxxxx`).
- **Remove unrelated host USB device probes** logged during `SetupDiGetClassDevs` enumeration.
- **Normalize local filesystem paths** (e.g., `<data_dir>\firmware/...`, `<data_dir>\tlv\...`).
- **Keep timestamps, states, `interval_units`, and packet counters verbatim.**
