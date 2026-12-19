# Verified Behavior: TP-Link UB500 (Realtek RTL8761BU)

This document records real-hardware verification logs captured with `switch2con.exe` and a **TP-Link UB500** USB Bluetooth dongle against a **Nintendo Switch 2** console.

## Environment & Device Metadata

| Item | Value |
| --- | --- |
| **Adapter** | TP-Link UB500 (Realtek RTL8761BU) |
| **USB VID:PID / Chipset** | `2357:0604` / `0x8771` (`Manufacturer: 0x005d`, ROM version `0x01`) |
| **Driver / Transport** | Windows Zadig **WinUSB** + `bluekitchen/btstack` (`hci_transport_h2_winusb`) |
| **Firmware** | `rtl8761bu_fw` (44,484 B) + `rtl8761bu_config` (6 B), `linux-firmware` tag `20260221` |
| **Target Console** | Nintendo Switch 2 |
| **Verified Date** | `2026-12-19` |
| **Source Log** | `build\Release\data\logs\btstack.log` |

> **Log Sanitization Note:** All timestamps, HCI/ATT state transitions, connection interval units, and packet counters below are verbatim from the captured `btstack.log`. Local adapter MAC octets (`6C:4C:BC:XX:XX:XX`, USB serial `xxxxxxxxxxxx`), console MAC octets (`3C:A9:AB:XX:XX:XX`, reversed payload `XX XX XX AB A9 3C`), unrelated host USB device probes, and local filesystem prefixes (`<data_dir>\...`) have been masked/normalized for publication.

---

## Summary of Verified Behaviors

| Scenario | Observed Result | Key Measurements |
| --- | --- | --- |
| **WinUSB Open & Realtek FW Init** | Pass | Total startup `324 ms` (`01:12:25.343` -> `01:12:25.667`); 44,484 B FW + 6 B config uploaded (`status=0`) |
| **Initial Pairing (`pair`)** | Pass | Pairing phase `1,624 ms` (`acl_in=36`, `acl_out=61`) -> `reason=0x13` handoff -> encrypted reconnection `2,070 ms` to `input_ready` |
| **Connection Interval Transition** | Pass | Initial link at `interval_units=12` (`15.0 ms`) -> `conn_update status=0 interval_units=4` (`5.0 ms` / `200 Hz`); immediate subsequent reconnects start directly at `interval_units=4` |
| **Wake-up (`0x81`) Reconnection** | Pass | Confirmed sleep wake (screen turned on): normal `0x00` `connect` timed out after `5 s`; `0x81` `wake --wait` reached `le_connected (interval_units=4)` in `1,990 ms` and `input_ready` in `+881 ms` (`2,905.81 ms` CLI total) |
| **Input Streaming Throughput (at 5 ms Interval)** | Pass (`184.4 Hz` 10 min soak; `62.4 Hz` pre-patch) | Before Realtek DLE ACL patch: `10 s` stream (`2,000` frames) delivered `+624` notifies (`62.4 Hz`, `3.0` ACL pkt/notify). After patch (`ENABLE_LE_LIMIT_ACL_FRAGMENT_BY_MAX_OCTETS` + `hci.c` Realtek override): `10 min` (`600 s`) `200 Hz` WS soak (`120,000` frames) delivered `+110,618` notifies (`184.4 Hz` avg, `181.4–186.8 Hz` per 30 s window, **`1.00` ACL pkt/notify**, `stackErrorCount=0`, `rumbleOverflowCount=0`, `0` disconnects) |
| **Unpair & Clean Re-Pair (`unpair`)** | Pass | `ltk_removed` + `pairing_cleared` (`03:19:28`), followed by clean fresh pairing on subsequent reconnect (`03:19:35`–`03:19:37`) |

---

## 1. Hardware Initialization & Firmware Upload

The dongle opens via `hci_transport_h2_winusb` (`vid_2357&pid_0604`), identifies chipset `0x8771`, downloads `rtl8761bu_config` (6 B) and `rtl8761bu_fw` (44,484 B), opens the per-adapter TLV file, and starts `ADV_IND` advertising within `324 ms`.

```text
[2026-12-19T01:12:25.343] S btstack runtime starting pid=37000
[2026-12-19T01:12:25.344] I btstack hci_transport_h2_winusb.c.407: registering packet handler
[2026-12-19T01:12:25.344] I btstack btstack_chipset_realtek.c.1392: USB Product ID: 0x8771
[2026-12-19T01:12:25.344] I btstack btstack_chipset_realtek.c.1346: Using firmware '<data_dir>\firmware/rtl8761bu_fw' and config '<data_dir>\firmware/rtl8761bu_config'
[2026-12-19T01:12:25.344] V realtek_firmware_configured dir=<data_dir>\firmware
...
[2026-12-19T01:12:25.345] I btstack hci_transport_h2_winusb.c.1202: usb_open: Device Path: \\?\usb#vid_2357&pid_0604#xxxxxxxxxxxx#{a5dcbf10-6530-11d2-901f-00c04fb951ed}
[2026-12-19T01:12:25.345] I btstack hci_transport_h2_winusb.c.979: Opening USB device: 00000000000003DC
[2026-12-19T01:12:25.345] I btstack hci_transport_h2_winusb.c.783: Scanning USB Entpoints:
[2026-12-19T01:12:25.345] I btstack hci_transport_h2_winusb.c.797: Interface #0, Alt #0, Pipe idx #0: type 3, id 0x81, max packet size 16,
[2026-12-19T01:12:25.345] I btstack hci_transport_h2_winusb.c.802: -> using 0x81 for HCI Events
[2026-12-19T01:12:25.345] I btstack hci_transport_h2_winusb.c.797: Interface #0, Alt #0, Pipe idx #1: type 2, id 0x02, max packet size 64,
[2026-12-19T01:12:25.345] I btstack hci_transport_h2_winusb.c.812: -> using 0x02 for ACL Data Out
[2026-12-19T01:12:25.345] I btstack hci_transport_h2_winusb.c.797: Interface #0, Alt #0, Pipe idx #2: type 2, id 0x82, max packet size 64,
[2026-12-19T01:12:25.345] I btstack hci_transport_h2_winusb.c.808: -> using 0x82 for ACL Data In
[2026-12-19T01:12:25.348] V realtek_read_mem complete status=0
[2026-12-19T01:12:25.361] I btstack hci.c.3194: Manufacturer: 0x005d
[2026-12-19T01:12:25.363] I btstack btstack_chipset_realtek.c.1241: Received ROM version 0x01
[2026-12-19T01:12:25.363] V realtek_read_rom_version complete status=0
[2026-12-19T01:12:25.365] I btstack btstack_chipset_realtek.c.542: Opened file <data_dir>\firmware/rtl8761bu_config and read 6 bytes
[2026-12-19T01:12:25.365] I btstack btstack_chipset_realtek.c.542: Opened file <data_dir>\firmware/rtl8761bu_fw and read 44484 bytes
[2026-12-19T01:12:25.365] I btstack btstack_chipset_realtek.c.1009: Firmware version: 0xdfc6d922
[2026-12-19T01:12:25.365] V realtek_read_mem complete status=0
[2026-12-19T01:12:25.367] V realtek_download_fw complete status=0
... (chunked firmware download) ...
[2026-12-19T01:12:25.632] V realtek_download_fw complete status=0
[2026-12-19T01:12:25.667] V tlv_path=<data_dir>\tlv\switch2con_6C-4C-BC-XX-XX-XX.tlv
[2026-12-19T01:12:25.667] V adv_data len=31 02 01 06 1B FF 53 05 01 00 03 7E 05 69 20 00 01 00 00 00 00 00 00 00 0F ...
[2026-12-19T01:12:25.667] S state initializing -> advertising
[2026-12-19T01:12:25.667] V hci_working advertising_addr=6C:4C:BC:XX:XX:XX
[2026-12-19T01:12:25.779] V hci_adv_enable complete status=0
```

---

## 2. Connection Interval Transitions (`15 ms -> 5 ms / 200 Hz`)

BLE connection intervals are logged in `1.25 ms` units:
- `interval_units=12` = `15.0 ms` (`66.7 Hz`)
- `interval_units=4` = `5.0 ms` (`200 Hz`)

### 2.1 Initial Pairing, `12 -> 4` Update, and Direct `4` Reconnect

1. During initial pairing (`01:16:57`), Switch 2 connects at `interval_units=12`, writes the LTK via custom GATT (`pairing_complete`), and disconnects with `reason=0x13` (`connection_ms=1624`).
2. `switch2con` immediately switches to targeted advertising (`adv_data` containing the console MAC). Switch 2 reconnects at `interval_units=12`, authenticates with the stored LTK, reaches `input_ready` / `connected` in `+2070ms`, and later transitions to `interval_units=4` via `conn_update status=0`.
3. After `disconnect` (`session_paused`) and `connect` (`session_resumed`), Switch 2 reconnects **directly** at `interval_units=4` (`01:18:34.022`) and reaches `connected` in `+819ms`.

```text
# 1) Initial pairing at interval_units=12 -> LTK stored -> pairing handoff (reason=0x13)
[2026-12-19T01:16:57.541] S state advertising -> le_connected
[2026-12-19T01:16:57.541] V +0ms le_connected status=0 handle=24 peer=3C:A9:AB:XX:XX:XX interval_units=12
[2026-12-19T01:16:58.731] V +1188ms command_notify_enabled
[2026-12-19T01:16:59.061] V +1519ms ltk_stored index=15 host=3C:A9:AB:XX:XX:XX
[2026-12-19T01:16:59.061] V +1519ms pairing_complete host=3C:A9:AB:XX:XX:XX
[2026-12-19T01:16:59.094] V +1551ms ltk_request handle=24 ediv=0x0000 rand=00 00 00 00 00 00 00 00
[2026-12-19T01:16:59.166] S state le_connected -> advertising
[2026-12-19T01:16:59.166] V adv_data len=31 02 01 06 1B FF 53 05 01 00 03 7E 05 69 20 00 01 00 XX XX XX AB A9 3C 0F ...
[2026-12-19T01:16:59.166] V att_disconnected
[2026-12-19T01:16:59.166] V hci_disconnected status=0 reason=0x13 handle=24 connection_ms=1624 acl_in=36 acl_out=61

# 2) Post-pairing encrypted connection at interval_units=12 -> conn_update to interval_units=4
[2026-12-19T01:16:59.345] S state advertising -> le_connected
[2026-12-19T01:16:59.345] V +0ms le_connected status=0 handle=24 peer=3C:A9:AB:XX:XX:XX interval_units=12
[2026-12-19T01:17:00.486] V +1140ms command_notify_enabled
[2026-12-19T01:17:00.699] V +1353ms ltk_request handle=24 ediv=0x0000 rand=00 00 00 00 00 00 00 00
[2026-12-19T01:17:00.699] V +1353ms ltk_callback_supplied handle=24
[2026-12-19T01:17:00.772] V +1426ms command_notify_enabled
[2026-12-19T01:17:01.311] V +1965ms input_notify_enabled
[2026-12-19T01:17:01.415] V +2070ms input_ready
[2026-12-19T01:17:01.415] S state le_connected -> connected
[2026-12-19T01:18:09.233] V +69887ms conn_update status=0 interval_units=4
[2026-12-19T01:18:31.767] S state connected -> paused
[2026-12-19T01:18:31.767] V +92422ms session_paused
[2026-12-19T01:18:31.778] V att_disconnected
[2026-12-19T01:18:31.778] V hci_disconnected status=0 reason=0x16 handle=24 connection_ms=92432 acl_in=58 acl_out=144

# 3) Immediate reconnect starting directly at interval_units=4
[2026-12-19T01:18:33.799] V ltk_loaded index=15 host=3C:A9:AB:XX:XX:XX
[2026-12-19T01:18:33.799] S state paused -> advertising
[2026-12-19T01:18:33.799] V session_resumed allow_pairing=false wake_console=false
[2026-12-19T01:18:34.022] S state advertising -> le_connected
[2026-12-19T01:18:34.022] V +0ms le_connected status=0 handle=24 peer=3C:A9:AB:XX:XX:XX interval_units=4
[2026-12-19T01:18:34.406] V +384ms command_notify_enabled
[2026-12-19T01:18:34.490] V +466ms ltk_request handle=24 ediv=0x0000 rand=00 00 00 00 00 00 00 00
[2026-12-19T01:18:34.490] V +466ms ltk_callback_supplied handle=24
[2026-12-19T01:18:34.513] V +489ms input_notify_enabled
[2026-12-19T01:18:34.513] V +489ms command_notify_enabled
[2026-12-19T01:18:34.793] V +769ms input_notify_enabled
[2026-12-19T01:18:34.842] V +819ms input_ready
[2026-12-19T01:18:34.842] S state le_connected -> connected
```

### 2.2 Saved Reconnection Transition (`12 -> 4`)

After a process restart (`01:40:46`), Switch 2 initially accepted the connection at `interval_units=12` and issued `conn_update status=0 interval_units=4` at `+6645ms`:

```text
[2026-12-19T01:40:46.405] S state advertising -> le_connected
[2026-12-19T01:40:46.406] V +0ms le_connected status=0 handle=24 peer=3C:A9:AB:XX:XX:XX interval_units=12
[2026-12-19T01:40:47.543] V +1136ms command_notify_enabled
[2026-12-19T01:40:47.756] V +1350ms ltk_request handle=24 ediv=0x0000 rand=00 00 00 00 00 00 00 00
[2026-12-19T01:40:47.756] V +1350ms ltk_callback_supplied handle=24
[2026-12-19T01:40:47.829] V +1422ms input_notify_enabled
[2026-12-19T01:40:47.829] V +1422ms command_notify_enabled
[2026-12-19T01:40:48.398] V +1991ms input_notify_enabled
[2026-12-19T01:40:48.533] V +2127ms input_ready
[2026-12-19T01:40:48.533] S state le_connected -> connected
[2026-12-19T01:40:53.052] V +6645ms conn_update status=0 interval_units=4
```

---

## 3. Wake Advertisement (`0x81`) Reconnection

When the console is asleep or disconnected, `switch2con` sets overall AD offset 16 (0-based; 1-based byte 17 of the 31-byte AD data, or offset 9 within the 24-byte Nintendo Manufacturer Payload) to `0x81` (vs. `0x00` for normal reconnect) alongside the reversed peer MAC (`XX XX XX AB A9 3C`).

### 3.1 Explicit `wake` from `paused` State

Triggered while paused (`01:19:09`): `explicit_wake_adv_triggered` emits `wake_adv_data`, the console establishes an LE link in `2,053 ms` directly at `interval_units=4`, restores encryption via `ltk_callback_supplied` at `+469ms`, and reaches `input_ready` / `connected` at `+807ms`. Note that this log excerpt does not record whether the console had entered sleep mode; see Section 3.3 for the isolated screen-off sleep-wake verification.

```text
[2026-12-19T01:19:07.642] S state advertising -> paused
[2026-12-19T01:19:07.642] V session_paused
[2026-12-19T01:19:09.669] S state paused -> wake_up
[2026-12-19T01:19:09.669] V wake_adv_data len=31 02 01 06 1B FF 53 05 01 00 03 7E 05 69 20 00 01 81 XX XX XX AB A9 3C 0F ...
[2026-12-19T01:19:09.669] S state wake_up -> advertising
[2026-12-19T01:19:09.669] V explicit_wake_adv_triggered
[2026-12-19T01:19:09.780] V hci_adv_enable complete status=0
[2026-12-19T01:19:11.722] S state advertising -> le_connected
[2026-12-19T01:19:11.722] V +0ms le_connected status=0 handle=24 peer=3C:A9:AB:XX:XX:XX interval_units=4
[2026-12-19T01:19:12.121] V +397ms command_notify_enabled
[2026-12-19T01:19:12.192] V +469ms ltk_request handle=24 ediv=0x0000 rand=00 00 00 00 00 00 00 00
[2026-12-19T01:19:12.192] V +469ms ltk_callback_supplied handle=24
[2026-12-19T01:19:12.217] V +493ms input_notify_enabled
[2026-12-19T01:19:12.217] V +493ms command_notify_enabled
[2026-12-19T01:19:12.476] V +752ms input_notify_enabled
[2026-12-19T01:19:12.530] V +807ms input_ready
[2026-12-19T01:19:12.530] S state le_connected -> connected
[2026-12-19T01:19:43.400] S state connected -> paused
[2026-12-19T01:19:43.400] V +31677ms session_paused
[2026-12-19T01:19:43.412] V att_disconnected
[2026-12-19T01:19:43.412] V hci_disconnected status=0 reason=0x16 handle=24 connection_ms=31688 acl_in=52 acl_out=99
```

### 3.2 Startup Wake (`wake_watchdog_elapsed`)

On process startup with an existing pairing (`03:12:07`), `wake_adv_data` (`0x81`) also transitions cleanly `advertising -> wake_up -> advertising -> le_connected` (`interval_units=4`) -> `connected` (`+782ms`). The `184 ms` connect latency (`03:12:07.476` -> `03:12:07.660`) indicates the console was already awake and scanning:

```text
[2026-12-19T03:12:07.476] V ltk_loaded index=15 host=3C:A9:AB:XX:XX:XX
[2026-12-19T03:12:07.476] S state advertising -> wake_up
[2026-12-19T03:12:07.476] V wake_adv_data len=31 02 01 06 1B FF 53 05 01 00 03 7E 05 69 20 00 01 81 XX XX XX AB A9 3C 0F ...
[2026-12-19T03:12:07.476] S state wake_up -> advertising
[2026-12-19T03:12:07.476] V hci_working advertising_addr=6C:4C:BC:XX:XX:XX
[2026-12-19T03:12:07.520] V wake_watchdog_elapsed
[2026-12-19T03:12:07.520] S state advertising -> wake_up
[2026-12-19T03:12:07.520] V adv_restart_skipped step=1
[2026-12-19T03:12:07.520] S state wake_up -> advertising
[2026-12-19T03:12:07.587] V hci_adv_enable complete status=0
[2026-12-19T03:12:07.660] S state advertising -> le_connected
[2026-12-19T03:12:07.660] V +0ms le_connected status=0 handle=24 peer=3C:A9:AB:XX:XX:XX interval_units=4
[2026-12-19T03:12:08.048] V +387ms command_notify_enabled
[2026-12-19T03:12:08.117] V +455ms ltk_request handle=24 ediv=0x0000 rand=00 00 00 00 00 00 00 00
[2026-12-19T03:12:08.117] V +456ms ltk_callback_supplied handle=24
[2026-12-19T03:12:08.150] V +489ms input_notify_enabled
[2026-12-19T03:12:08.150] V +489ms command_notify_enabled
[2026-12-19T03:12:08.388] V +727ms input_notify_enabled
[2026-12-19T03:12:08.444] V +782ms input_ready
[2026-12-19T03:12:08.444] S state le_connected -> connected
[2026-12-19T03:12:27.057] V hci_disconnected status=0 reason=0x16 handle=24 connection_ms=19396 acl_in=52 acl_out=120
```

### 3.3 Isolated Sleep-Wake Verification (Screen-Off Sleep -> Wake)

Confirmed with the Nintendo Switch 2 placed into sleep mode (screen off):
1. Switch 2 disconnected on sleep entry (`reason=0x13`) at `04:02:31.845` and ignored normal `0x00` advertising for `~47 s`, including an explicit `switch2con connect --wait --timeout 5` (`session_resumed allow_pairing=false wake_console=false`), which returned `TIMEOUT`.
2. Running `switch2con wake --wait --timeout 15` emitted `wake_adv_data` (`0x81` at AD offset 16) at `04:03:23.951` (`explicit_wake_adv_triggered` at `04:03:23.952`, `hci_adv_enable complete` at `04:03:24.064`).
3. Switch 2 woke up (visually confirmed: console screen turned on), established `le_connected` directly at `interval_units=4` (`5.0 ms`) at `04:03:25.942` (`1,990 ms` after `explicit_wake_adv_triggered` / `1,878 ms` after `hci_adv_enable complete`), completed LTK auth at `+509ms`, and reached `input_ready` / `connected` at `+881ms` (`2,905.81 ms` total CLI wait time).

```text
# 1) Console enters sleep (reason=0x13); normal 0x00 advertising does not reconnect
[2026-12-19T04:02:31.845] S state connected -> advertising
[2026-12-19T04:02:31.845] V adv_data len=31 02 01 06 1B FF 53 05 01 00 03 7E 05 69 20 00 01 00 XX XX XX AB A9 3C 0F ...
[2026-12-19T04:02:31.845] V att_disconnected
[2026-12-19T04:02:31.845] V hci_disconnected status=0 reason=0x13 handle=24 connection_ms=6508 acl_in=54 acl_out=172 input_notifies=24
... (~47 s of 0x00 advertising with no connection) ...
[2026-12-19T04:03:18.882] V ltk_loaded index=15 host=3C:A9:AB:XX:XX:XX
[2026-12-19T04:03:18.882] V adv_data len=31 02 01 06 1B FF 53 05 01 00 03 7E 05 69 20 00 01 00 XX XX XX AB A9 3C 0F ...
[2026-12-19T04:03:18.882] V session_resumed allow_pairing=false wake_console=false
... (connect --wait --timeout 5 timed out) ...
[2026-12-19T04:03:23.922] S state advertising -> paused
[2026-12-19T04:03:23.922] V session_paused

# 2) Explicit 0x81 wake advertisement wakes console (screen turned on)
[2026-12-19T04:03:23.951] S state paused -> wake_up
[2026-12-19T04:03:23.951] V wake_adv_data len=31 02 01 06 1B FF 53 05 01 00 03 7E 05 69 20 00 01 81 XX XX XX AB A9 3C 0F ...
[2026-12-19T04:03:23.952] S state wake_up -> advertising
[2026-12-19T04:03:23.952] V explicit_wake_adv_triggered
[2026-12-19T04:03:24.053] V hci_adv_enable complete status=0
[2026-12-19T04:03:24.064] V hci_adv_enable complete status=0
[2026-12-19T04:03:25.942] S state advertising -> le_connected
[2026-12-19T04:03:25.942] V +0ms le_connected status=0 handle=24 peer=3C:A9:AB:XX:XX:XX interval_units=4
[2026-12-19T04:03:26.355] V +411ms command_notify_enabled
[2026-12-19T04:03:26.452] V +509ms ltk_request handle=24 ediv=0x0000 rand=00 00 00 00 00 00 00 00
[2026-12-19T04:03:26.452] V +509ms ltk_callback_supplied handle=24
[2026-12-19T04:03:26.480] V +537ms input_notify_enabled
[2026-12-19T04:03:26.480] V +537ms command_notify_enabled
[2026-12-19T04:03:26.759] V +816ms input_notify_enabled
[2026-12-19T04:03:26.824] V +881ms input_ready
[2026-12-19T04:03:26.824] S state le_connected -> connected
[2026-12-19T04:03:26.824] V +882ms first_input_notify
[2026-12-19T04:03:39.401] S state connected -> paused
[2026-12-19T04:03:39.401] V +13459ms session_paused
[2026-12-19T04:03:39.413] V att_disconnected
[2026-12-19T04:03:39.413] V hci_disconnected status=0 reason=0x16 handle=24 connection_ms=13469 acl_in=52 acl_out=99 input_notifies=1
```

---

## 4. Outbound ACL Traffic at 5 ms Interval (`interval_units=4`)

### 4.1 Session Summary from `btstack.log`

`switch2con` sends GATT Input Report notifications on demand (when controller state changes, input stream updates arrive, or lease expiration triggers neutral compensation), rather than flooding empty frames every 5 ms while idle. Consequently:
- **Idle baseline** across pre-patch encrypted connections (27 B fragmentation) is **`acl_out=99`** (`acl_in=51..52`), regardless of connection duration (`2.6 s` to `31.7 s`). After the Realtek DLE unfragmented LE ACL patch, command responses are also unfragmented, lowering the idle baseline to **`acl_out≈52`** (`57` after 5 initial/test input notifies).
- **Active input sessions** add outbound notifications (`att_server_notify`) directly onto `acl_out` over the 5 ms (`interval_units=4`) link.

| Log Timestamp (Disconnect) | `connection_ms` | Interval (`units`) | `acl_in` | `acl_out` | ACL Packets Above Idle Baseline (approx.) | Session Notes |
| --- | ---: | --- | ---: | ---: | ---: | --- |
| `01:18:31.778` | 92,432 | `12 -> 4` (at `+69.9 s`) | 58 | 144 | +45 | Post-pairing test with button/stick inputs |
| `01:18:54.492` | 20,469 | `4` | 53 | 115 | +16 | Direct 5 ms reconnect + short inputs |
| `01:19:43.412` | 31,688 | `4` | 52 | 99 | 0 | Wake reconnect, idle baseline (no extra inputs) |
| `01:42:06.900` | 80,494 | `12 -> 4` (at `+6.6 s`) | 57 | 750 | +651 | Active on-demand input session at 5 ms interval (~9.3 ACL pkt/s avg) |
| `02:46:43.985` | 4,515 | `4` | 51 | 99 | 0 | Quick connect/disconnect idle baseline |
| `03:12:27.057` | 19,396 | `4` | 52 | 120 | +21 | Startup wake + short input checks |
| `03:19:25.289` | 7,873 | `4` | 58 | 159 | +60 | Input checks before console-initiated disconnect |
| `03:19:28.139` | 2,584 | `12` | 52 | 99 | 0 | Idle connection prior to `unpair` |
| `03:53:29.855` | 60,039 | `4` | 51 | 1,974 | +1,875 | Pre-patch 10 s 200 Hz WS benchmark (`input_notifies=626`; `+624` notifies in 10 s = `62.4 Hz`, `3.0` ACL pkt/notify) |
| `04:03:39.413` | 13,469 | `4` | 52 | 99 | 0 | Confirmed sleep-wake reconnect, idle baseline (`input_notifies=1`) |
| `20:22:46.257` | 643,286 | `4` | 51 | 110,680 | +110,623 | Post-patch 10 min (`600 s`) 200 Hz WS soak (`input_notifies=110628`; `+110,618` notifies in `599.995 s` = `184.4 Hz`, `1.00` ACL pkt/notify, `stackErrorCount=0`) |

> **Note on `inputNotifyCount` vs. `acl_out`:** `acl_out` logged on `hci_disconnected` counts HCI ACL packets (combining command responses, input notifications, and L2CAP fragmentation of 63-byte reports) and is therefore not a 1:1 count of GATT input notifications. Exact GATT notification counters are exposed via `inputNotifyCount` / `connectionInputNotifyCount` (`switch2con diagnostics` / `GET /api/v1/diagnostics`) and logged as `input_notifies` on `hci_disconnected` in newer builds.

### 4.2 Active On-Demand Input Session Excerpt (`acl_out=750`)

```text
[2026-12-19T01:40:46.405] S state advertising -> le_connected
[2026-12-19T01:40:46.406] V +0ms le_connected status=0 handle=24 peer=3C:A9:AB:XX:XX:XX interval_units=12
[2026-12-19T01:40:48.533] V +2127ms input_ready
[2026-12-19T01:40:48.533] S state le_connected -> connected
[2026-12-19T01:40:53.052] V +6645ms conn_update status=0 interval_units=4
[2026-12-19T01:41:15.541] V +29135ms ltk_loaded index=15 host=3C:A9:AB:XX:XX:XX
[2026-12-19T01:41:15.541] V +29135ms session_resume_active_connection
[2026-12-19T01:42:06.889] S state connected -> paused
[2026-12-19T01:42:06.889] V +80483ms session_paused
[2026-12-19T01:42:06.900] V att_disconnected
[2026-12-19T01:42:06.900] V hci_disconnected status=0 reason=0x16 handle=24 connection_ms=80494 acl_in=57 acl_out=750
```

### 4.3 Timed 10 s 200 Hz WebSocket Input Benchmark (Pre-Patch Baseline, `input_notifies=626`)

Streaming `2,000` input frames over `WS /ws/v1/input?neutralOnClose=true` at `5.0 ms` (`200.0 Hz`) intervals for `10.0 s` while connected at `interval_units=4` (`5.0 ms`) yielded the following `GET /api/v1/diagnostics` delta:

| Metric | Value |
| --- | --- |
| Stream duration / WS frames sent | `10.0 s` / `2,000` frames (`200.0 Hz`) |
| `inputNotifyCount` (`connectionInputNotifyCount`) | `2 -> 626` (`+624` notifications) |
| **Effective GATT notification rate** | **`62.4 Hz`** (`~16.0 ms` / notify) |
| `aclOutCount` (`connectionAclOutCount`) | `102 -> 1,974` (`+1,872` ACL packets) |
| **HCI ACL packets per 63 B Input Report** | **`3.0`** (controller LE ACL buffer size = `27 B`) |
| `actualIntervalMs` / `stackErrorCount` / `rumbleOverflowCount` | `5.0 ms` (`interval_units=4`) / `0` / `0` |

**Estimated bottleneck:** `ENABLE_LE_DATA_LENGTH_EXTENSION` is already enabled in `src/core/btstack_config.h`, while the dongle reports a `27 B` controller LE ACL buffer (`hci_le_read_buffer_size: acl size 27, acl count 8`), so each `70 B` ATT+L2CAP PDU (`63 B` report) is fragmented into `3` HCI ACL packets at the HCI layer. Assuming roughly `1` HCI ACL packet is transmitted per `5 ms` connection event, the theoretical ceiling is `~66.7 Hz` (`200 Hz / 3`), which closely matches the observed `62.4 Hz`. In addition, while a notification send (`att_server_request_to_send_notification`) is in flight, incoming input updates overwrite the latest pending state rather than queuing, so intermediate frames are coalesced.

Reproduce with a connected session using [`examples/node/benchmark_ws_input.mjs`](../../examples/node/benchmark_ws_input.mjs):

```powershell
node examples/node/benchmark_ws_input.mjs --duration 10 --hz 200
```

```text
[2026-12-19T03:52:29.554] I btstack hci.c.3067: hci_le_read_buffer_size: acl size 27, acl count 8
...
[2026-12-19T03:52:29.815] S state advertising -> le_connected
[2026-12-19T03:52:29.815] V +0ms le_connected status=0 handle=24 peer=3C:A9:AB:XX:XX:XX interval_units=4
...
[2026-12-19T03:52:30.766] V +950ms input_ready
[2026-12-19T03:52:30.766] S state le_connected -> connected
[2026-12-19T03:52:30.766] V +950ms first_input_notify
[2026-12-19T03:52:45.786] V +15970ms first_user_input_notify
[2026-12-19T03:53:29.844] S state connected -> paused
[2026-12-19T03:53:29.844] V +60029ms session_paused
[2026-12-19T03:53:29.855] V att_disconnected
[2026-12-19T03:53:29.855] V hci_disconnected status=0 reason=0x16 handle=24 connection_ms=60039 acl_in=51 acl_out=1974 input_notifies=626
```

### 4.4 Post-Patch 10-Minute (600 s) 200 Hz WebSocket Input Soak (`input_notifies=110628`)

Enabling `ENABLE_LE_LIMIT_ACL_FRAGMENT_BY_MAX_OCTETS` with the guarded Realtek (`0x005d`) DLE unfragmented ACL patch in `cmake/FetchDependencies.cmake` eliminates the `3x` HCI fragmentation (`27 + 27 + 16 B` → single `70 B` HCI ACL packet) while keeping `interval_units=4` (`5.0 ms`), LE 2M PHY (`tx_phy=2`, `rx_phy=2`), and DLE `251 B`.

Reproduce with [`examples/node/benchmark_ws_input.mjs`](../../examples/node/benchmark_ws_input.mjs):

```powershell
node examples/node/benchmark_ws_input.mjs --duration 600 --hz 200 --sample-sec 30
```

| Metric | Value |
| --- | --- |
| Stream duration / WS frames sent | `599.995 s` / `120,000` frames (`200.0 Hz`) |
| Client inter-send interval (`min` / `p50` / `p95` / `p99` / `max`) | `4.520` / `4.999` / `5.018` / `5.041` / `5.482 ms` |
| `inputNotifyCount` (`connectionInputNotifyCount`) | `5 -> 110,623` (`+110,618` notifications) |
| **Effective GATT notification rate** | **`184.4 Hz`** (`181.4–186.8 Hz` across all 30 s windows) |
| `aclOutCount` (`connectionAclOutCount`) | `57 -> 110,675` (`+110,618` ACL packets) |
| **HCI ACL packets per 63 B Input Report** | **`1.00`** (unfragmented DLE PDU over LE 2M PHY) |
| `actualIntervalMs` / `actualIntervalUnits` / `fastIntervalOk` | `5.0 ms` / `4` / `true` (throughout all samples) |
| `stackErrorCount` / `rumbleOverflowCount` / `aclRxStallCount` | `0` / `0` / `0` |
| Post-soak console response (OBS visual check) | Pass (`press down` / `press up` immediately moved menu selection) |

#### 30-Second Interval Trend

| Elapsed (`s`) | `deltaNotifies` | `effectiveHz` | `aclPerNotify` | `intervalUnits` | `stackErrorCount` |
| ---: | ---: | ---: | ---: | ---: | ---: |
| 30.00 | 5,530 | 184.3 | 1.00 | 4 | 0 |
| 60.01 | 5,444 | 181.4 | 1.00 | 4 | 0 |
| 90.01 | 5,472 | 182.4 | 1.00 | 4 | 0 |
| 120.02 | 5,504 | 183.4 | 1.00 | 4 | 0 |
| 150.02 | 5,489 | 182.9 | 1.00 | 4 | 0 |
| 180.03 | 5,505 | 183.5 | 1.00 | 4 | 0 |
| 210.03 | 5,549 | 184.9 | 1.00 | 4 | 0 |
| 240.04 | 5,521 | 184.0 | 1.00 | 4 | 0 |
| 270.04 | 5,504 | 183.4 | 1.00 | 4 | 0 |
| 300.05 | 5,577 | 185.9 | 1.00 | 4 | 0 |
| 330.05 | 5,529 | 184.3 | 1.00 | 4 | 0 |
| 360.06 | 5,569 | 185.6 | 1.00 | 4 | 0 |
| 390.06 | 5,576 | 185.8 | 1.00 | 4 | 0 |
| 420.07 | 5,606 | 186.8 | 1.00 | 4 | 0 |
| 450.07 | 5,591 | 186.3 | 1.00 | 4 | 0 |
| 480.08 | 5,545 | 184.8 | 1.00 | 4 | 0 |
| 510.08 | 5,537 | 184.5 | 1.00 | 4 | 0 |
| 540.09 | 5,532 | 184.4 | 1.00 | 4 | 0 |
| 570.09 | 5,538 | 184.6 | 1.00 | 4 | 0 |

```text
[2026-12-19T20:12:02.770] I btstack hci.c.3043: hci_read_buffer_size: ACL size module 1021 -> used 1021, count 6 / SCO size 255, count 12
[2026-12-19T20:12:02.776] I btstack hci.c.3074: hci_le_read_buffer_size: acl size 27, acl count 8
[2026-12-19T20:12:02.782] I btstack hci.c.3087: hci_le_read_maximum_data_length: tx octets 251, tx time 17040 us
[2026-12-19T20:12:02.969] S state advertising -> le_connected
[2026-12-19T20:12:02.969] V +0ms le_connected status=0 handle=24 peer=3C:A9:AB:XX:XX:XX interval_units=4
[2026-12-19T20:12:03.032] V +60ms phy_update status=0 tx_phy=2 rx_phy=2
[2026-12-19T20:12:03.043] V +71ms dle_change max_tx_octets=251 max_tx_time=2120 max_rx_octets=251 max_rx_time=2120
[2026-12-19T20:12:03.715] V +745ms input_ready
[2026-12-19T20:12:03.715] S state le_connected -> connected
[2026-12-19T20:12:03.715] V +745ms first_input_notify
[2026-12-19T20:12:11.075] V +8104ms first_user_input_notify
[2026-12-19T20:22:46.245] S state connected -> paused
[2026-12-19T20:22:46.245] V +643275ms session_paused
[2026-12-19T20:22:46.257] V att_disconnected
[2026-12-19T20:22:46.257] V hci_disconnected status=0 reason=0x16 handle=24 connection_ms=643286 acl_in=51 acl_out=110680 input_notifies=110628
```

---

## 5. Additional Verified Operations (`unpair` & Re-Pair)

Calling `unpair` removes the stored LTK (`ltk_removed`), clears pairing state (`pairing_cleared`), and disconnects cleanly (`reason=0x16`). A subsequent `connect` (`session_resumed allow_pairing=false`) immediately re-establishes a fresh pairing because the stored LTK had been removed by `unpair` (the intermediate `session_paused` at `03:19:31` reflects an extra `disconnect` while already paused):

```text
[2026-12-19T03:19:27.642] V +2087ms input_ready
[2026-12-19T03:19:27.642] S state le_connected -> connected
[2026-12-19T03:19:28.112] V +2558ms ltk_removed index=15 host=3C:A9:AB:XX:XX:XX
[2026-12-19T03:19:28.112] S state connected -> paused
[2026-12-19T03:19:28.112] V +2558ms pairing_cleared
[2026-12-19T03:19:28.139] V att_disconnected
[2026-12-19T03:19:28.139] V hci_disconnected status=0 reason=0x16 handle=24 connection_ms=2584 acl_in=52 acl_out=99
[2026-12-19T03:19:31.542] V session_paused
[2026-12-19T03:19:35.406] S state paused -> advertising
[2026-12-19T03:19:35.406] V session_resumed allow_pairing=false wake_console=false
[2026-12-19T03:19:35.824] S state advertising -> le_connected
[2026-12-19T03:19:35.824] V +0ms le_connected status=0 handle=24 peer=3C:A9:AB:XX:XX:XX interval_units=12
[2026-12-19T03:19:37.197] V +1371ms ltk_stored index=15 host=3C:A9:AB:XX:XX:XX
[2026-12-19T03:19:37.197] V +1371ms pairing_complete host=3C:A9:AB:XX:XX:XX
```

---

## 6. Pending Real-Hardware Captures

The following scenarios have not yet been captured in `btstack.log` / `diagnostics` (or remain as follow-up optimizations):

- **HD Rumble 2 reception**: Capturing `switch2con rumble --watch` output (`sequence`, `leftMotor`, `rightMotor`) and `diagnostics` `rumbleSequence` / `rumbleOverflowCount` during in-game rumble.
- **30-byte live IMU (`0x1E`)**: Verifying gyro/accelerometer input acceptance in a motion-enabled game.
- **`15 ms -> 5 ms` transition vs. `first_user_input_notify` timing**: Comparing `conn_update interval_units=4` against `first_input_notify` / `first_user_input_notify` timestamps when a connection starts at `interval_units=12`.
- **Multi-minute idle soak stability**: Active 10-minute 200 Hz soak is verified (`110,618` notifies, `0` disconnects/errors); a 10+ minute idle-only connection soak has not yet been logged separately.
- **Closing the remaining ~184–194 → 200 Hz gap**: Investigating single-flight `input_send_requested` coalescing vs. pipelined notification callbacks if exact `200.0 Hz` zero-drop delivery is required.
