# Switch 2 Pro Controller BLE Protocol Specification

This document describes the BLE protocol specification required to communicate with a Nintendo Switch 2 console as a **pure Nintendo Switch 2 Pro Controller (`VID=0x057E`, `PID=0x2069`)**.

---

## 1. Basic Identification

| Item | Value |
| --- | --- |
| **Vendor ID (VID)** | `0x057E` (Nintendo, LE: `7E 05`) |
| **Product ID (PID)** | `0x2069` (Switch 2 Pro Controller, LE: `69 20`) |
| **Bluetooth Company Identifier** | `0x0553` (Nintendo, LE: `53 05`) |
| **GAP Device Name (`0x2a00`)** | `"Pro Controller"` |
| **GAP Appearance (`0x2a01`)** | `0x0A81` (LE: `81 0A`) |
| **Preferred Connection Interval** | `4 units` (`5.0 ms`, `4 * 1.25 ms`) |

---

## 2. BLE Advertising & Console Wake-up

### 2.1 Advertising Data Structure (31 Bytes Total)
Composed of Flags (3 bytes) + Manufacturer Specific Data AD structure (28 bytes: 1-byte length + 1-byte AD Type + 2-byte Company ID + 24-byte payload).

| Offset | Length | Description | Value (Hex) |
| --- | ---: | --- | --- |
| 0..2 | 3 | AD Flags (`BLUETOOTH_DATA_TYPE_FLAGS`) | `02 01 06` |
| 3 | 1 | Manufacturer Data Length (`1 + 2 + 24`) | `1B` (27) |
| 4 | 1 | AD Type (`0xFF`: Manufacturer Specific Data) | `FF` |
| 5..6 | 2 | Company ID (`0x0553` LE) | `53 05` |
| 7..30 | 24 | Nintendo Manufacturer Payload | See table below |

#### Nintendo Manufacturer Payload (24 Bytes)

| Payload Offset | Length | Purpose | Value |
| --- | ---: | --- | --- |
| 0..2 | 3 | Protocol header | `01 00 03` |
| 3..4 | 2 | VID (LE) | `7E 05` |
| 5..6 | 2 | PID (LE) | `69 20` |
| 7..8 | 2 | Device type / flags | `00 01` |
| **9** (AD offset 16, 0-based) | **1** | **Wake byte** | **Normal: `0x00` / Wake request: `0x81`** |
| **10..15** | **6** | **Target Switch 2 `BD_ADDR` (LE)** | `00 00 00 00 00 00` when unpaired; peer console address in reverse byte order when reconnecting |
| 16 | 1 | Capability flags | `0x0F` |
| 17..23 | 7 | Reserved | `00 00 00 00 00 00 00` |

- **How Wake-up works**: Setting offset 10..15 to the bonded Switch 2's address and offset 9 to **`0x81`** in `ADV_IND` causes a sleeping Switch 2 console to detect the advertisement, wake up, and initiate an LE connection.
- Pending wake requests are cleared on connection establishment or stop to prevent unintended automatic re-wake.

### 2.2 Raw HCI Advertising Command Sequence
Advertising parameters and data are configured sequentially using BTstack raw HCI commands (initiated by a 100 ms timer, advancing on each `HCI_EVENT_COMMAND_COMPLETE`):

1. `hci_le_set_advertise_enable(0)`
2. `hci_le_set_advertising_parameters(min=0x0030, max=0x0030, type=0x00 [ADV_IND], own_addr_type=0x00 [Public], peer_addr_type=0x00, peer_addr=0, channel_map=0x07, filter_policy=0x00)`
3. `hci_le_set_advertising_data(31, advertising_packet)`
4. `hci_le_set_scan_response_data(0, zeros)`
5. `hci_le_read_advertising_channel_tx_power()`
6. `hci_le_set_advertise_enable(1)`

---

## 3. Fixed GATT Handle Layout (ATT DB)

Because the Switch 2 console expects the exact attribute handle layout of a physical Pro Controller 2, `att_db_util_set_next_handle` is used to place **proprietary services before GAP (`0x1800`) and GATT (`0x1801`)**. All attributes are created with `ATT_SECURITY_NONE`, and `NOTIFY` characteristics automatically receive a CCCD at the immediately following handle (`+1`).

| Handle | Type | UUID | Properties / Role |
| --- | --- | --- | --- |
| `0x0001` | Service | `00c5af5d-1964-4e30-8f51-1956f96bd280` | Auxiliary Service 1 |
| `0x0003` | Char | `00c5af5d-1964-4e30-8f51-1956f96bd281` | READ \| DYNAMIC (value: `04 00 05 00 01 01 00`) |
| `0x0005` | Char | `00c5af5d-1964-4e30-8f51-1956f96bd282` | WRITE \| DYNAMIC |
| `0x0007` | Char | `00c5af5d-1964-4e30-8f51-1956f96bd283` | READ (fixed value: `36 80 74 ee bb 3d 8e 13`) |
| `0x0008` | Service | `ab7de9be-89fe-49ad-828f-118f09df7fd0` | **Main Nintendo Switch 2 Service** |
| `0x000a` | Char | `ab7de9be-89fe-49ad-828f-118f09df7fd2` | READ \| NOTIFY \| DYNAMIC (+ Desc `0x000c`) |
| **`0x000e`** | **Char** | `7492866c-ec3e-4619-8258-32755ffcc0f8` | **Input Report (READ \| NOTIFY \| DYNAMIC)** |
| **`0x000f`** | **CCCD** | `0x2902` (auto-generated) | **Input Notification Enable (`kInputCccdHandle`)** |
| `0x0010` | Desc | `679d5510-5a24-4dee-9557-95df80486ecb` | READ \| WRITE \| DYNAMIC |
| **`0x0012`** | **Char** | `cc483f51-9258-427d-a939-630c31f72b05` | **HD Rumble 2 Receive (`kVibrationWriteHandle`, WRITE_WITHOUT_RESPONSE)** |
| `0x0014` | Char | `649d4ac9-8eb7-4e6c-af44-1ea54fe5f005` | WRITE_WITHOUT_RESPONSE \| DYNAMIC |
| **`0x0016`** | **Char** | `3dacbc7e-6955-40b5-8eaf-6f9809e8b379` | **Command Receive (`kCommandWriteHandle`, WRITE_WITHOUT_RESPONSE)** |
| `0x0018` | Char | `4147423d-fdae-4df7-a4f7-d23e5df59f8d` | WRITE_WITHOUT_RESPONSE \| DYNAMIC |
| `0x001a` | Char | `c765a961-d9d8-4d36-a20a-5315b111836a` | NOTIFY \| DYNAMIC (+ Desc `0x001c`) |
| **`0x001e`** | **Char** | `506d9f7d-4278-4e95-a549-326ba77657e0` | **Command Response Send (`kCommandResponseHandle`, NOTIFY \| DYNAMIC)** |
| **`0x001f`** | **CCCD** | `0x2902` (auto-generated) | **Command Response Notification (`kCommandResponseCccdHandle`)** |
| `0x0020` | Desc | `b746df8c-f358-495b-9cd2-e3bbeda4f979` | READ \| WRITE \| DYNAMIC |
| `0x0022` | Char | `d3bd69d2-841c-4241-ab15-f86f406d2a80` | NOTIFY \| DYNAMIC (+ Desc `0x0024`) |
| `0x0026` | Char | `ab7de9be-89fe-49ad-828f-118f09df7fde` | READ \| NOTIFY \| DYNAMIC (+ Desc `0x0028`) |
| `0x002a` | Char | `ab7de9be-89fe-49ad-828f-118f09df7fdf` | WRITE_WITHOUT_RESPONSE \| DYNAMIC |
| `0x002c` | Char | `cc483f51-9258-427d-a939-630c31f72b06` | WRITE_WITHOUT_RESPONSE \| DYNAMIC |
| `0x002e` | Char | `7492866c-ec3e-4619-8258-32755ffcc05f` | READ \| NOTIFY \| DYNAMIC (+ Desc `0x0030`) |
| `0x0032` | Char | `3dacbc7e-6955-40b5-8eaf-6f9809e8b380` | WRITE_WITHOUT_RESPONSE \| DYNAMIC |
| `0x0033` | Service | `0x1800` (GAP) | `0x2a00` (`"Pro Controller"`), `0x2a01` (`81 0a`) |
| `0x0038` | Service | `0x1801` (GATT) | Standard GATT Service |

---

## 4. Custom GATT Pairing, LTK Derivation & TLV Persistence

### 4.1 Security Manager (SM) Configuration
- IO Capability: `IO_CAPABILITY_NO_INPUT_NO_OUTPUT`
- AuthReq: `SM_AUTHREQ_SECURE_CONNECTION | SM_AUTHREQ_BONDING`
- Bondable mode: `gap_set_bondable_mode(1)`
- Custom LTK Callback: `sm_register_ltk_callback(&ltk_callback)` returns the saved LTK when `HCI_SUBEVENT_LE_LONG_TERM_KEY_REQUEST` arrives during reconnection.

### 4.2 Custom Pairing Sequence (Command `0x15`)
During initial pairing ("Change Grip/Order" screen), the Switch 2 performs pseudo-OOB pairing over GATT:

- Fixed constant **`kLtkKeyB1`** (16 bytes):
  `5C F6 EE 79 2C DF 05 E1 BA 2B 63 25 C4 1A 5F 10`

| Step | Command (`cmd/subcmd`) | Payload Received from Switch 2 | Controller Processing & Response |
| ---: | --- | --- | --- |
| 1 | `0x15 / 0x01` | Switch 2 console `BD_ADDR` (LE, 6B) at offset 10..15 | Record `peer_address_le` and reply `01 04 01` + local `BD_ADDR` (LE, 6B) |
| 2 | `0x15 / 0x04` | 16B encryption seed at offset 9..24 | Derive 16B LTK as `g_ltk[i] = command[9 + 15 - i] ^ kLtkKeyB1[15 - i]`, reply `01` + `kLtkKeyB1` (16B) |
| 3 | `0x15 / 0x02` | 16B challenge at offset 9..24 (byte-reversed via `reversed_block(command, 9)`) | Compute `AES-128-ECB(key=g_ltk, in=challenge)`, reply `01` + ciphertext (16B) |
| 4 | `0x15 / 0x03` | Finalize notification | Set `pairing_info_ready = true`, reply `01`. Convert `g_ltk` to `ltk_le` and store along with `peer_address_le` into `le_device_db` (with BTstack's internal reversed order matching `g_ltk`) |

### 4.3 TLV Persistence & Pairing Mode Switching
- Storage filename: `<tlv_dir>/switch2con_<LOCAL_BD_ADDR_WITH_HYPHEN>.tlv`
- When `allow_pairing = true` (initial pairing / re-pairing), existing entries in `le_device_db` are deleted before advertising starts so stale LTKs do not interfere with re-pairing.
- When `allow_pairing = false` (normal reconnection), entries with `BD_ADDR_TYPE_LE_PUBLIC` and a non-zero LTK are loaded from `le_device_db` at startup for Advertising peer address matching (offset 10..15) and `ltk_callback`.

---

## 5. Command Protocol & Virtual SPI Flash

### 5.1 Command Write (handle `0x0016`) Prefix Stripping
Payloads written by the Switch 2 to `0x0016` begin with a **33-byte (`0x21`) variable prefix** (which may contain non-zero rumble/status data), followed immediately by the command body.
- **Mandatory rule**: Whenever `payload.size() >= 0x21 + 4` (37 bytes or more), **unconditionally strip the leading 33 bytes** without inspecting their contents before decoding the command.

### 5.2 Command Response (handle `0x001e`) Format
Responses are sent via Notify using the structure below (matching hardware behavior, `command_notify_enabled` is treated as active upon receiving writes on `0x0016`):

```text
[0x00 x 14 bytes] + [cmd_header 4 bytes (replace byte[1] 0x91 with 0x01)] + [10 78 00 00] + [data...]
```

### 5.3 Supported Commands

| `cmd` | `subcmd` | Description | Response `data` |
| --- | --- | --- | --- |
| `0x01` | `0x0c` | NFC init probe | `61 12 50 0d` (4B) |
| `0x07` | `0x01` | Init / handshake | `00` |
| `0x0c` | `0x01` | Status query | `00 00 00 00 07 07 01 00 00 00 00 00` |
| `0x0c` | `0x02..0x05` | Feature select (set mask `0x02` / enable `0x04` / disable `0x05`, tracked statefully) | `00 00 00 00` |
| `0x10` | `0x01` | Firmware info | `02 01 04 02 0c 00 00 00 00 02 03 00` (12B) |
| `0x11` | `0x01` | Device info 1 | `01 00 00 00` |
| `0x11` | `0x03` | Device info 2 (29B) | `01 20 03 00 00 0a e8 1c 3b 79 7d 8b 3a 0a e8 9c 42 58 a0 0b 42 0a e8 9c 41 58 a0 0b 41` |
| `0x15` | `0x01..0x04` | Custom pairing | See Section 4.2 |
| `0x16` | `0x01` | Handshake | `0x00` × 24 bytes |
| **`0x18`** | **`0x01`** | **Final startup sequence command** | `00 00 40 f0 00 00 60 00` (8B) |
| `0x02` | `0x04` | Virtual SPI Flash read | `command[8]` is length (max `0x78`), `command[12..15]` is LE32 address. Returns `command[8..15]` (with byte[1]=`0`) + read bytes |

### 5.4 Virtual SPI Flash Memory Map (`0x02 / 0x04`)
Unmapped ranges default to `0xFF`; responses are returned whenever a read overlaps any defined block.

| Start Address | Size | Contents |
| --- | ---: | --- |
| `0x013000` | 37 B | Serial number (`HEJ71001123456`, etc.), VID/PID (`7E 05 69 20`), color info, etc. |
| `0x013040` | 16 B | Device-specific parameters (`3B E0 D3 41 C6 60 6A BC 4D D7 A2 BB 71 1E DD 37`) |
| `0x013060` | 0 B | Empty existence-check block (`0xFF` response) |
| `0x013080` | 40 B | Left stick factory calibration |
| `0x0130A8` | 9 B | Left stick supplemental data |
| `0x0130C0` | 40 B | Right stick factory calibration (same data as `0x013080`) |
| `0x0130E8` | 9 B | Right stick supplemental data |
| `0x013100` | 24 B | Sensor calibration, etc. |
| `0x1FC040` | 0 B | Empty existence-check block (`0xFF` response) |

### 5.5 `inputReady` Activation Criteria
Within the same connection epoch, the session transitions to `connected` (`inputReady = true`) and begins sending Input Reports only after **both** conditions are satisfied:
1. Input CCCD (`0x000f`) is enabled for Notification (`0x0001`).
2. The response packet to the final startup command `0x18 / 0x01` (header bytes `[14..17] == 18 01 01 01`) has completed transmission via `att_server_notify`.

---

## 6. Maintaining the 5 ms Connection Interval

- At stack initialization, `gap_set_connection_parameter_range` sets `le_conn_interval_min = 4`, `le_conn_interval_max = 4` (`4 * 1.25 ms = 5.0 ms`), `latency = 0`, and `supervision_timeout = 10..400`.
- On `GAP_SUBEVENT_LE_CONNECTION_COMPLETE`, if the session is active, `gap_request_connection_parameter_update(handle, 4, 4, 0, 400)` is sent immediately, and `HCI_SUBEVENT_LE_CONNECTION_UPDATE_COMPLETE` records whether `interval == 4` was established (`fastIntervalOk`).

---

## 7. 63-Byte Input Report Format (handle `0x000e`)

Controller state is packed into a **63-byte** report and sent via `att_server_notify`.

| Byte | Purpose | Details |
| ---: | --- | --- |
| `0` | `counter` | 8-bit sequence counter incremented by `+1` per report (`0..255` wrap) |
| `1` | Battery & Power | `(level << 2) \| (charging ? 0x02 : 0) \| (external_power ? 0x01 : 0)` (`level=0..9`, default `level=8` = `0x20`) |
| `2` | Buttons Byte 0 | `bit0`: B, `bit1`: A, `bit2`: Y, `bit3`: X, `bit4`: R, `bit5`: ZR, `bit6`: PLUS, `bit7`: R_STICK_PRESS |
| `3` | Buttons Byte 1 | `bit0`: DPAD_DOWN, `bit1`: DPAD_RIGHT, `bit2`: DPAD_LEFT, `bit3`: DPAD_UP, `bit4`: L, `bit5`: ZL, `bit6`: MINUS, `bit7`: L_STICK_PRESS |
| `4` | Buttons Byte 2 | `bit0`: HOME, `bit1`: CAPTURE, `bit2`: GR, `bit3`: GL, `bit4`: C |
| `5..7` | Left Stick (L) | 12-bit X + 12-bit Y packed into 3 bytes (see below) |
| `8..10` | Right Stick (R) | 12-bit X + 12-bit Y packed into 3 bytes (see below) |
| `11` | Feature Flags | `0x38` when `FEATURE_RUMBLE (0x20)` is enabled, `0x30` when disabled |
| `12..13` | Reserved / Unused | `0x00` |
| `14` | Motion Length | When `FEATURE_IMU (0x04)` is enabled: `0x1E` with live 30B IMU / `0x28` when zero-filled; `0x00` when disabled |
| `15..62` | Motion / IMU Block | When live IMU is active: 30B quaternion + Q16.16 accel carrier in Bytes `15..44` (`45..62` zero); otherwise all `0x00` |

#### 12-Bit Stick Packing
An input value `v ∈ [-100, 100]` is converted to `packed = round((clamp(v, -100, 100) + 100) * 4095.0 / 200.0)` (center `≈ 2048`) and stored across 3 bytes:
- `byte[offset + 0] = packed_x & 0xFF`
- `byte[offset + 1] = ((packed_y & 0x0F) << 4) | ((packed_x >> 8) & 0x0F)`
- `byte[offset + 2] = (packed_y >> 4) & 0xFF`

---

## 8. 42-Byte HD Rumble 2 Packet Specification (handle `0x0012`)

Packets of 42 bytes (`0x2a`) or more written by the Switch 2 to `0x0012` (`WRITE_WITHOUT_RESPONSE`) are decoded as HD Rumble 2 events.

### 8.1 Packet Structure

| Offset | Length | Contents |
| ---: | ---: | --- |
| `0` | 1 | Header / sequence |
| **`1..16`** | **16** | **Left motor block** (1 leading byte + 3 × 40-bit LE fields) |
| **`17..32`** | **16** | **Right motor block** (1 leading byte + 3 × 40-bit LE fields) |
| `33..41` | 9 | Trailing metadata |

Inside each motor block (starting at offset `m ∈ {1, 17}`), the three **40-bit little-endian values** `packed` at `m+1`, `m+6`, `m+11` contain four 10-bit fields each:
- `bit 0..9`: `freq_0`
- `bit 10..19`: `amp_0` (`(packed >> 10) & 0x3FF`)
- `bit 20..29`: `freq_1`
- `bit 30..39`: `amp_1` (`(packed >> 30) & 0x3FF`)

Normalized intensity is computed independently for left and right as the maximum across all 3 fields × 2 samples = 6 amplitude samples, scaled by **`max_amp / 1023.0`** (`0.0..1.0`).

### 8.2 Event FIFO & Epoch Management
- Because Switch 2 rumble writes arrive in ~5 ms bursts, the receive callback pushes `sequence`, `epoch`, `timestampUs` (microseconds since connection start), `leftMotor`, and `rightMotor` into a **512-entry FIFO**.
- **On overflow**: Discards the queue, increments `overflowCount`, and pushes a neutral `(0, 0)` compensation event.
- **On disconnect**: Increments `epoch`, clears the FIFO, and immediately pushes a `(0, 0)` event so client apps never leave rumble stuck on.

---

## 9. Realtek RTL8761BU / WinUSB Implementation Notes

### 9.1 Firmware Requirements
The target chipset (`0x8771` / RTL8761BU) requires firmware and config upload during BTstack pre-init. Per BTstack's convention, local filenames must **omit the `.bin` extension**:

| Upstream (`linux-firmware` tag `20260221`) | Local Filename | Size | SHA256 |
| --- | --- | ---: | --- |
| `rtl_bt/rtl8761bu_fw.bin` | `rtl8761bu_fw` | 44,484 B | `1D7A9597349AD89344FA16C1913D3E39E9A12E966E417CA16871BC79BBE59EDB` |
| `rtl_bt/rtl8761bu_config.bin` | `rtl8761bu_config` | 6 B | `6C28A3F07C6A30ED208C4B64862A23F02B7D93543EA980EDD24DF16BAB45095F` |
| `LICENCE.rtlwifi_firmware.txt` | `LICENCE.rtlwifi_firmware.txt` | - | `A61351665B4F264F6C631364F85B907D8F8F41F8B369533EF4021765F9F3B62E` |

### 9.2 Upstream BTstack Patches
At CMake configure time (`cmake/FetchDependencies.cmake`), the following upstream BTstack patches are applied automatically:

1. **WinUSB control transfer length** (`platform/windows/hci_transport_h2_winusb.c`):
   - Before: `setup_packet.Length = sizeof(size);`
   - After: `setup_packet.Length = (USHORT) size;`
2. **Realtek DLE unfragmented LE ACL TX** (`src/hci.c`, with `ENABLE_LE_LIMIT_ACL_FRAGMENT_BY_MAX_OCTETS` enabled in `src/core/btstack_config.h`):
   - Realtek RTL8761BU (`manufacturer == 0x005d`) reports a legacy `27 B` value in `HCI_LE_Read_Buffer_Size`, yet negotiates `251 B` LE Data Length Extension (`HCI_SUBEVENT_LE_DATA_LENGTH_CHANGE`) and accepts unfragmented `70 B` ATT+L2CAP PDUs (63-byte Input Reports) within its `acl_data_packet_length` (`1,021 B`).
   - Allowing `max_acl_data_packet_length = connection->le_max_tx_octets` under that guarded condition reduces each 63-byte notification from `3` HCI ACL fragments to `1`, raising sustained throughput at a `5 ms` connection interval from `~62 Hz` to `~184–194 Hz`.

### 9.3 Long-Running ACL RX Stall Detection
To distinguish WinUSB ACL IN pipe stalls or adapter degradation after long idle periods, diagnostics track:
- If a connection disconnects **500 ms or longer** after `connection_started_at` with `connectionAclInCount == 0` (normally the Switch sends CCCD writes within ~300 ms), `aclRxStallCount` is incremented and logged.
