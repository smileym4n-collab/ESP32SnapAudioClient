# Snapclient Companion App API

Base URL:

```text
http://<esp-ip>:8080
```

Snapclient mode exposes this HTTP API. Bluetooth mode does not expose it.

## GET /api/status

Returns the current local ESP32 firmware state for SnapApp.

Example response:

```json
{
  "project": "ESP32 Audio Client",
  "version": "2.4.0",
  "firmwareVersion": "2.4.0",
  "board": "ESP32-WROVER-IE-N16R8",
  "hardware": "tpa3126",
  "flash_size_mb": 16,
  "ota_partition_size": 6553600,
  "ota_supported": true,
  "update_in_progress": false,
  "runtime_mode": "snapclient",
  "power_source": "mains",
  "channel_mode": "stereo",
  "bluetooth_name": "CoolCube",
  "battery": {
    "available": false
  },
  "supply": {
    "available": true,
    "voltage": 15.84
  },
  "amplifier": {
    "state": "playing",
    "fault": false
  },
  "capabilities": {
    "channel_modes": ["stereo", "left", "right"],
    "bluetooth_name": true,
    "power_source": true,
    "battery_telemetry": false,
    "supply_telemetry": true,
    "snapclient_dsp": false,
    "snapclient_dsp_update": false,
    "firmware_update": true
  }
}
```

Fields:

| Field | Type | Notes |
| --- | --- | --- |
| `project` | string | Human-readable firmware/project name |
| `version` | string | Legacy firmware version field, same value as `firmwareVersion` |
| `firmwareVersion` | string | Firmware version to display in SnapApp |
| `board` | string | Target board/module name |
| `hardware` | string | PCB the firmware was built for, for example `tpa3126`. Check this before OTA so a build for one PCB is not flashed onto another |
| `flash_size_mb` | number | Detected flash chip size in MB |
| `ota_partition_size` | number | Inactive OTA app partition size in bytes, or `0` if unavailable |
| `ota_supported` | boolean | `true` when `POST /api/firmware` can accept app-image uploads |
| `update_in_progress` | boolean | `true` while a firmware upload is active |
| `runtime_mode` | string | Current mode; `/api/status` is available in Snapclient mode |
| `power_source` | string | Saved power source: `battery` or `mains` |
| `channel_mode` | string | Current local output routing: `stereo`, `left`, or `right` |
| `bluetooth_name` | string | Saved Bluetooth device name used on later Bluetooth-mode boots |
| `battery.available` | boolean | `true` when the INA236 is detected and a reading is available |
| `battery.voltage` | number | INA236 bus/4S pack voltage in volts |
| `battery.percent` | number | Estimated 4S battery percentage, `0..100` |
| `battery.current` | number | Signed INA236 current in amperes; positive for load draw from `IN+` to `IN-` |
| `battery.power` | number | INA236 power usage in watts |
| `supply.available` | boolean | `true` when the PVDD supply sense has a reading (TPA3126 board) |
| `supply.voltage` | number | PVDD input supply voltage in volts, from the GPIO36 divider |
| `amplifier.state` | string | `off`, `dac-released`, `enabled-muted`, `playing`, or `fault` |
| `amplifier.fault` | boolean | `true` when a TPA3126 FAULTZ event is latched; audio stays shut down until cleared on the serial console |
| `capabilities.channel_modes` | string array | Channel modes accepted by `POST /api/channel-mode` |
| `capabilities.bluetooth_name` | boolean | `true` when `POST /api/bluetooth-name` is available |
| `capabilities.power_source` | boolean | `true` when `POST /api/power-source` is available |
| `capabilities.battery_telemetry` | boolean | `true` when this firmware supports INA236 voltage/current/power telemetry; `false` on the TPA3126 board |
| `capabilities.supply_telemetry` | boolean | `true` when the `supply` object is reported |
| `capabilities.snapclient_dsp` | boolean | `false`; firmware DSP/EQ controls are not available |
| `capabilities.snapclient_dsp_update` | boolean | `false`; DSP/EQ updates are not supported |
| `capabilities.firmware_update` | boolean | `true` when `POST /api/firmware` is available |

When battery sensing is unavailable:

```json
{
  "battery": {
    "available": false
  }
}
```

When `power_source` is `mains`, companion apps should hide battery UI. The
status response reports `battery.available: false`.

## POST /api/channel-mode

Sets local Snapclient output routing.

Request:

```http
POST /api/channel-mode
Content-Type: application/json
```

```json
{
  "channel_mode": "left"
}
```

Allowed `channel_mode` values:

| Value | Behavior |
| --- | --- |
| `stereo` | Left input to left DAC channel, right input to right DAC channel |
| `left` | Left input duplicated to both DAC channels |
| `right` | Right input duplicated to both DAC channels |

Successful responses return the same shape as `GET /api/status`.

Invalid requests return:

```json
{
  "error": "invalid_channel_mode",
  "allowed": ["stereo", "left", "right"]
}
```

## POST /api/power-source

Sets whether this device should be treated as a battery-powered or mains-powered
client. The setting is saved in ESP32 preferences and survives reboots and OTA
updates.

Request:

```http
POST /api/power-source
Content-Type: application/json
```

```json
{
  "power_source": "mains"
}
```

Allowed `power_source` values:

| Value | Behavior |
| --- | --- |
| `battery` | Report INA236 pack voltage, percentage, current, and power when available |
| `mains` | Suppress battery readings and report `battery.available: false` |

Successful responses return the same shape as `GET /api/status`.

Invalid requests return:

```json
{
  "error": "invalid_power_source",
  "allowed": ["battery", "mains"]
}
```

## POST /api/bluetooth-name

Sets the Bluetooth device name that will be used the next time the firmware boots into Bluetooth mode. This endpoint is only available while the device is running in Snapclient mode on Wi-Fi.

Request:

```http
POST /api/bluetooth-name
Content-Type: application/json
```

```json
{
  "bluetooth_name": "CoolCube Kitchen"
}
```

Allowed `bluetooth_name` value:

| Rule | Value |
| --- | --- |
| Length | 1 to 31 characters |
| Characters | Printable ASCII, excluding `"` and `\` |

Successful responses return the same shape as `GET /api/status`.

Invalid requests return:

```json
{
  "error": "invalid_bluetooth_name",
  "max_length": 31
}
```

## POST /api/dsp

Runs speaker DSP commands, the same ones as the serial console (`dsp help` lists them). This endpoint is only available while the device is running in Snapclient mode on Wi-Fi. Settings saved with `dsp save` are used in both modes.

Request:

```http
POST /api/dsp
Content-Type: text/plain
```

```text
dsp low peq 1 peak 4800 4 -6
high gain -1
dsp status
```

- One command per line, up to 64 lines and 191 characters a line.
- The `dsp` prefix is optional; blank lines and lines starting with `#` are skipped.
- A form field `cmd` is accepted in place of a plain-text body.

The response is `text/plain`: each command echoed as `> dsp ...`, followed by its console reply (at most 24 KB). The same text is printed on the serial console. Changes apply at once and are lost at reboot unless `dsp save` is sent.

```bash
curl --data-binary 'dsp status' -H 'Content-Type: text/plain' http://<client-ip>:8080/api/dsp
```

## GET /dsp

A small web page (also at `/`) for the same commands: a command box, buttons for status, load, presets, tone off, save and help, and the reply log. It loads nothing from the internet.

## POST /api/firmware

Uploads a prebuilt PlatformIO firmware `.bin` app image to the inactive OTA partition. This endpoint is only available while the device is running in Snapclient mode on Wi-Fi.

Request:

```http
POST /api/firmware
Content-Type: application/octet-stream
Content-Length: <firmware size in bytes>
X-Firmware-Filename: firmware.bin
```

Request body:

- raw firmware `.bin` app image
- no multipart wrapper
- no JSON envelope

Successful response:

```json
{
  "ok": true,
  "message": "Firmware accepted. Rebooting."
}
```

Failure response:

```json
{
  "ok": false,
  "error": "image_too_large",
  "message": "Firmware image is larger than the OTA partition"
}
```

After a successful upload the device reboots. Companion apps should poll `GET /api/status` until the device returns and reports its new `firmwareVersion`.
