# AI Thinker M62 12F Board Learning Demo

Hands-on firmware for learning the AI Thinker M62 12F board and the BL616 chip through the Bouffalo SDK.

This is not a polished product or production IoT app. It is a small lab project that puts several board features in one place so you can see how WiFi, BLE, GPIO, lwIP, FreeRTOS, and the SDK build system fit together.

## What It Does

- Connects to a 2.4 GHz WiFi network as a station
- Serves a tiny HTTP dashboard at `http://<board-ip>/`
- Starts a board AP hotspot from the web UI
- Advertises as a BLE peripheral named `BL616 RGB Binky`
- Exposes a custom BLE GATT sensor service
- Reads a DHT11 on GPIO
- Drives RGB, white, and warm LEDs
- Shows how SDK examples can be combined into one learning firmware

## Board Target

- Board used: `AI Thinker M62 12F`
- Chip: `BL616`
- SDK board target used for building: `bl616dk`

Build:

```bash
make CHIP=bl616 BOARD=bl616dk
```

Flash:

```bash
make flash CHIP=bl616 BOARD=bl616dk COMX=/dev/ttyUSB0
```

## WiFi Setup

Edit these placeholders in `main.c` before building:

```c
static char wifi_ssid[] = "YOUR_SSID";
static char wifi_password[] = "YOUR_PASSWORD";
```

The station path follows the SDK WiFi manager flow:

- `async_register_event_filter(EV_WIFI, ...)`
- `wifi_task_create()`
- `fhost_init()`
- `wifi_mgmr_task_start()` after `CODE_WIFI_ON_INIT_DONE`
- `wifi_mgmr_sta_quickconnect()` after `CODE_WIFI_ON_MGMR_DONE`

## Hotspot Mode

The web UI has a `Start Hotspot` button.

Current AP settings:

- SSID: `BL616_HOTSPOT`
- Password: `12345678`
- Security: `WPA2`
- IP: `192.168.4.1`
- DHCP server: enabled

This is for learning AP mode and station/AP state handling, not for secure deployment.

## BLE

Use nRF Connect or another BLE scanner:

1. Scan for `BL616 RGB Binky`
2. Connect
3. Read the sensor data characteristic
4. Enable notifications on the sensor data characteristic
5. Write any byte to the trigger characteristic to push an update

Web UI BLE buttons:

- `Send BLE Update`
- `Start BLE`

## GPIO Used

- `IO1` red LED
- `IO30` green LED
- `IO0` blue LED
- `IO29` white LED
- `IO27` warm LED
- `IO3` DHT11 data

## SDK References

These are the SDK examples this project is based on:

- `bouffalo_sdk/examples/wifi/sta/wifi_http/main.c` for WiFi firmware/task startup
- `bouffalo_sdk/examples/wifi/sta/wifi_tcp/main.c` for the same event-driven WiFi pattern
- `bouffalo_sdk/examples/wifi/coex/wifi_ble/main.c` for running WiFi and BLE together
- `bouffalo_sdk/examples/wifi/sta/smartconfig_softap/main.c` for SoftAP/AP startup
- `bouffalo_sdk/examples/btble/peripheral/main.c` for BLE controller, host, and advertising startup
- `bouffalo_sdk/examples/btble/peripheral/ble_tp_svc.c` for custom GATT service structure
- `bouffalo_sdk/examples/wifi/defconfig` inherited by this project for WiFi defaults

## Learn More

Read `LEARNING_GUIDE.md` for the detailed walk-through of how this firmware maps to the SDK examples and APIs.
