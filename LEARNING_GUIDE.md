# AI Thinker M62 12F RGB WiFi + BLE Learning Guide

This is a learning project for the AI Thinker M62 12F board built on the Bouffalo SDK. It is intentionally structured as a small standalone app so you can trace the whole stack from boot to WiFi, BLE, LEDs, DHT11, and the web UI.

Target chip: BL616.

## 1. What This Project Is

The firmware does five things:

- connects to WiFi as a station
- serves an HTTP page on port 80
- advertises as a BLE peripheral
- exposes a BLE GATT sensor service
- drives RGB, white, and warm LEDs plus a DHT11 sensor

The app lives in one file on purpose: `main.c`. That makes it easier to see how the SDK pieces fit together.

## 2. Why These Files Exist

### `main.c`

This is the whole app.

It contains:

- board init
- WiFi boot logic
- BLE boot logic
- GATT service
- HTTP server
- DHT11 driver logic
- LED control logic

### `CMakeLists.txt`

This tells the SDK build system:

- use this folder as the project
- compile `main.c`
- add the include paths needed for WiFi, BLE, lwIP, and async events

### `defconfig`

This is the build configuration overlay.

It pulls in the WiFi defaults from the SDK and then enables the Bluetooth/BLE controller settings this app needs.

### `README.md`

Short usage doc.

### `WORKLOG.md`

Debug history and final notes from the build process.

### `monitor.py`

Serial monitor helper.

### `flash_prog_cfg.ini`

Flash tool config.

## 3. How The SDK Is Organized

Bouffalo SDK is split into layers.

### Board / SoC layer

Handles:

- clocks
- GPIO
- flash
- RF calibration
- board support

### WiFi stack

This project uses the WiFi6 host and manager path:

- `wifi_task_create()`
- `fhost_init()`
- `wifi_mgmr_task_start()`
- `wifi_mgmr_sta_quickconnect()`

### BLE stack

BLE is split into:

- controller: `btble_controller_init()`
- host: `bt_enable()`
- HCI bridge: `hci_driver_init()`
- GATT API: `bt_gatt_service_register()`, `bt_le_adv_start()`

### Network stack

The HTTP server uses lwIP netconn APIs:

- `netconn_new()`
- `netconn_bind()`
- `netconn_listen()`
- `netconn_accept()`
- `netconn_recv()`

### RTOS layer

FreeRTOS creates the tasks and keeps the app event-driven.

## 4. Build Path

The build flow is:

1. `Makefile` includes `project.build`
2. `project.build` loads `defconfig`
3. CMake configures the SDK project
4. `CMakeLists.txt` tells it to compile `main.c`

Build:

```bash
make CHIP=bl616 BOARD=bl616dk
```

Flash:

```bash
make flash CHIP=bl616 BOARD=bl616dk COMX=/dev/ttyUSB0
```

## 5. Top-Level Runtime Flow

At boot, `main()` does this:

1. `board_init()`
2. `rgb_led_init()`
3. `wifi_led_disconnected()`
4. `rfparam_init(0, NULL, 0)`
5. `tcpip_init(NULL, NULL)`
6. create WiFi task
7. create BLE task
8. create reconnect task
9. create DHT11 task
10. start scheduler

## 6. `main.c` Structure

`main.c` is split into these blocks:

1. includes and config
2. shared globals
3. BLE sensor service
4. DHT11 read logic
5. LED control
6. HTML UI string
7. HTTP server handlers
8. WiFi event handlers
9. FreeRTOS startup tasks

That order matters because later code depends on earlier globals and callbacks.

## 7. WiFi Implementation

### What starts WiFi

```c
static void wifi_start_firmware_task(void *param)
{
    async_register_event_filter(EV_WIFI, wifi_event_handler, NULL);
    wifi_task_create();
    fhost_init();
    vTaskDelete(NULL);
}
```

This matches the SDK style: the WiFi event filter is registered first, then the WiFi firmware task and host are started.

### What the WiFi events do

```c
static void wifi_event_handler(async_input_event_t ev, void *priv)
```

Important cases:

- `CODE_WIFI_ON_INIT_DONE` -> start the WiFi manager
- `CODE_WIFI_ON_MGMR_DONE` -> connect using `wifi_mgmr_sta_quickconnect()`
- `CODE_WIFI_ON_GOT_IP` -> start the HTTP server
- `CODE_WIFI_ON_DISCONNECT` -> trigger reconnect

### Why connect on events

The WiFi manager and firmware need to be ready before you call the connect routine. That is why this code does not connect from `main()`.

### Example snippet

```c
case CODE_WIFI_ON_MGMR_DONE:
    wifi_led_connecting();
    wifi_mgmr_sta_quickconnect(wifi_ssid,
                               wifi_password[0] != '\0' ? wifi_password : NULL,
                               0,
                               0);
    break;
```

## 8. BLE Implementation

### What starts BLE

```c
static void ble_start_task(void *param)
{
    btble_controller_init(configMAX_PRIORITIES - 1);
    hci_driver_init();
    bt_enable(ble_enable_cb);
    vTaskDelete(NULL);
}
```

This is the controller/host bootstrap used by the SDK examples.

### What `bt_enable_cb()` does

```c
static void ble_enable_cb(int err)
```

When BLE is enabled it:

- sets the device name
- registers the connection callbacks
- registers the GATT service
- generates the first sensor payload
- starts advertising

### Advertising

```c
static void ble_start_adv(void)
```

The project advertises as a connectable peripheral with a visible name:

- `BL616 RGB Binky`

It prints:

- `Starting BLE stack`
- `BLE enabled`
- `BLE advertising started as 'BL616 RGB Binky'`

### Connection callbacks

```c
static void ble_connected(struct bt_conn *conn, u8_t err)
static void ble_disconnected(struct bt_conn *conn, u8_t reason)
```

These store the active connection and restart advertising after disconnect.

### Custom GATT service

UUID base:

- `4d1a0001-8e2c-4b52-9b78-2b0b1f2a0001`

Characteristics:

- `...0002` trigger write characteristic
- `...0003` data read/notify characteristic

The sensor value is formatted as text:

```text
T=16.30,H=52.10
```

### Read path

```c
static ssize_t sensor_data_read(...)
```

It returns the current DHT11 snapshot as a string.

### Write path

```c
static ssize_t sensor_ctl_write(...)
```

Any write triggers a refresh and notify.

### CCC path

```c
static void sensor_ccc_changed(...)
```

When notify is enabled, the code sends the current sensor value immediately.

## 9. DHT11 Implementation

The DHT11 is attached to `GPIO_PIN_3`.

### Why the read is a bit manual

DHT11 is a timing-based single-wire protocol, so the code bit-bangs the pin instead of using a protocol peripheral.

### Read sequence

```c
static int dht11_read(int *temp_int, int *temp_dec, int *hum_int, int *hum_dec)
```

Flow:

1. drive low for 20 ms
2. drive high briefly
3. switch to input with pull-up
4. wait for response low
5. wait for response high
6. wait for first data low pulse
7. read 40 bits
8. verify checksum

### Why the snapshot helpers exist

```c
static void dht11_store(...)
static void dht11_load(...)
```

These keep the sensor state consistent when the DHT11 task, BLE notify path, and HTTP JSON path all read the same values.

### DHT11 task

```c
static void dht11_task(void *param)
```

It runs once every 2 seconds and updates the shared sensor snapshot.

## 10. GPIO And Board LEDs

Pin map:

- `IO1` red
- `IO30` green
- `IO0` blue
- `IO29` white
- `IO27` warm
- `IO3` DHT11

### LED meaning

- red -> disconnected
- blue -> connecting
- green -> connected
- red + green -> retrying

### Why `set` and `reset` matter

The board LEDs are active-low in this project.

That means:

- `bflb_gpio_set()` turns a channel on
- `bflb_gpio_reset()` turns it off

## 11. HTTP Server And Frontend

### Server path

The server is a small netconn loop:

```c
static void http_server_task(void *param)
```

### Routes

- `/` -> HTML page
- `/api/state` -> JSON state snapshot
- `/api/hotspot` -> start the board AP hotspot
- `/api/hotspot_stop` -> stop the board AP hotspot
- `/api/set/<color>/<0|1>` -> set LED state
- `/api/ble_push` -> push current DHT11 value to BLE
- `/api/ble_start` -> restart BLE advertising

### Hotspot mode

This project toggles AP mode directly from the HTTP handler.

When `/api/hotspot` is called, `main.c`:

- sets `is_hotspot_mode = true`
- fills a `wifi_mgmr_ap_params_t`
- starts AP mode with `wifi_mgmr_ap_start(&config)`

The current config is:

- SSID: `BL616_HOTSPOT`
- password: `12345678`
- security: `WPA2`
- channel: `6`
- AP IP: `192.168.4.1`
- DHCP server: enabled

When `/api/hotspot_stop` is called, the app:

- clears `is_hotspot_mode`
- calls `wifi_mgmr_ap_stop()`
- returns to the normal reconnect flow

The SDK AP example uses the same idea, but through the manager callbacks:

- wait for `CODE_WIFI_ON_MGMR_DONE`
- call `wifi_mgmr_sta_enable()`
- call `wifi_mgmr_ap_enable()`
- start AP with `wifi_mgmr_ap_start(wifi_if, AP_SSID, 0, AP_PASSWD, AP_CHANNEL)`
- react to `CODE_WIFI_ON_AP_STARTED`

### Frontend buttons

The HTML string contains buttons for:

- AP hotspot control
- BLE update
- BLE start

The page polls `/api/state` every 2 seconds.

## 12. File-by-File Reading Order

If you want to learn this project in order, read these files like this:

1. `README.md` for the short usage view
2. `LEARNING_GUIDE.md` for the architecture view
3. `main.c` from top to bottom
4. `CMakeLists.txt` to see how the SDK build is wired
5. `defconfig` to see what features are enabled
6. `WORKLOG.md` to understand the debugging path
7. SDK examples:
   - `bouffalo_sdk/examples/btble/peripheral/main.c`
   - `bouffalo_sdk/examples/btble/peripheral/ble_tp_svc.c`
   - `bouffalo_sdk/examples/wifi/coex/wifi_ble/main.c`

## 13. Example Snippets To Compare With The SDK

### BLE startup in this project

```c
btble_controller_init(configMAX_PRIORITIES - 1);
hci_driver_init();
bt_enable(ble_enable_cb);
```

### BLE peripheral example in the SDK

```c
btble_controller_init(configMAX_PRIORITIES - 1);
hci_driver_init();
bt_enable(bt_enable_cb);
```

### WiFi connect in this project

```c
wifi_mgmr_sta_quickconnect(wifi_ssid,
                           wifi_password[0] != '\0' ? wifi_password : NULL,
                           0,
                           0);
```

### WiFi example pattern in the SDK

The SDK WiFi examples also use event-driven startup and connect from manager-ready events instead of from `main()`.

### Hotspot/AP example in the SDK

```c
static void ap_start_task(void *param)
{
    vTaskDelay(pdMS_TO_TICKS(200));
    wifi_mgmr_sta_enable();
    wifi_interface_t wifi_if = wifi_mgmr_ap_enable();
    wifi_mgmr_ap_start(wifi_if, AP_SSID, 0, AP_PASSWD, AP_CHANNEL);
    vTaskDelete(NULL);
}
```

That example is useful because it shows the SDK side of AP mode setup: enable the AP interface, start it after WiFi manager init, and let the AP-started event drive the next step.

## 14. Things That Were Important During Debugging

- BLE headers needed extra include paths in `CMakeLists.txt`
- WiFi config had to be inherited from the SDK WiFi defaults
- BLE controller config had to match the coex-style BL616 controller library
- DHT11 timing had to wait for the response pulse before reading data bits
- Sensor state needed critical sections so BLE and HTTP saw the same snapshot

## 15. What To Remember

This project is a good example of how the Bouffalo SDK is layered:

- board and HAL first
- RF calibration next
- WiFi and BLE boot through tasks
- networking through lwIP
- user-visible state through LEDs, HTTP, and BLE GATT

The code is intentionally close to the SDK examples so you can cross-reference behavior against the official sample projects.
