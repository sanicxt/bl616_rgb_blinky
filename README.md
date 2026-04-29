# AI Thinker M62 12F Learning Demo

Hands-on learning project for the AI Thinker M62 12F board and BL616 chip.

This is a small demo meant to explore how the board works, not a serious production app.

Target chip: BL616.

## Features

- WiFi station connect from `main.c`
- HTTP dashboard on `http://<ip>/`
- BLE peripheral sensor service
- RGB + white + warm LEDs
- DHT11 sensor on GPIO
- a few cool board tricks you can poke at while learning the SDK

## Quick Start

Build:

```bash
make CHIP=bl616 BOARD=bl616dk
```

Flash:

```bash
make flash CHIP=bl616 BOARD=bl616dk COMX=/dev/ttyUSB0
```

## WiFi

Edit these in `main.c`:

```c
static char wifi_ssid[] = "YOUR_SSID";
static char wifi_password[] = "YOUR_PASSWORD";
```

The app uses `wifi_mgmr_sta_quickconnect()` and expects a 2.4 GHz AP.

## BLE

Device name:

- `BL616 RGB Binky`

Use nRF Connect:

1. Scan
2. Connect
3. Read the sensor data characteristic
4. Enable notify on that characteristic
5. Write any byte to the trigger characteristic

Web UI buttons:

- `Send BLE Update`
- `Start BLE`

## GPIO

Pins:

- `IO1` red LED
- `IO30` green LED
- `IO0` blue LED
- `IO29` white LED
- `IO27` warm LED
- `IO3` DHT11 data

## Learn More

See `LEARNING_GUIDE.md` for the full SDK and project structure breakdown.
