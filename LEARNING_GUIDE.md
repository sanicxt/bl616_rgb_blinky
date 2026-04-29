# AI Thinker M62 12F Learning Guide

This guide explains the firmware as a learning map for the AI Thinker M62 12F board and BL616 chip. The project intentionally combines several SDK ideas in one small app so you can inspect the board from multiple angles: WiFi station mode, AP hotspot mode, BLE GATT, GPIO LEDs, a DHT11 sensor, lwIP networking, and FreeRTOS tasks.

This is not written like a production project. It is written so the moving parts are visible.

## 1. What You Are Learning

The firmware demonstrates these BL616/Bouffalo SDK pieces:

- board startup with `board_init()`
- RF setup with `rfparam_init()`
- FreeRTOS task startup with `xTaskCreate()` and `vTaskStartScheduler()`
- WiFi firmware startup with `wifi_task_create()` and `fhost_init()`
- WiFi manager events through `async_register_event_filter()`
- station connection with `wifi_mgmr_sta_quickconnect()`
- AP hotspot startup with `wifi_mgmr_ap_start()`
- IP networking with lwIP `tcpip_init()` and netconn APIs
- BLE controller/host startup with `btble_controller_init()`, `hci_driver_init()`, and `bt_enable()`
- BLE advertising with `bt_le_adv_start()`
- custom BLE GATT service registration with `bt_gatt_service_register()`
- GPIO setup and pin reads/writes with `bflb_gpio_*()`
- timing-sensitive sensor reads with `bflb_mtimer_get_time_us()`

## 2. Board And Build Target

- Physical board used: `AI Thinker M62 12F`
- Chip: `BL616`
- SDK board target: `bl616dk`

The SDK does not need a separate board folder for this module in this project. The firmware uses the SDK's `bl616dk` board target and defines the pins directly in `main.c`.

Build:

```bash
make CHIP=bl616 BOARD=bl616dk
```

Flash:

```bash
make flash CHIP=bl616 BOARD=bl616dk COMX=/dev/ttyUSB0
```

## 3. Project Files

`main.c` is the whole demo firmware.

It contains:

- WiFi credentials placeholders
- GPIO pin definitions
- LED helpers
- DHT11 bit-banged reader
- BLE GATT service
- BLE advertising startup
- HTTP page string
- HTTP route handlers
- WiFi event handler
- FreeRTOS task creation

`CMakeLists.txt` connects this standalone folder to the Bouffalo SDK build system.

It does three important things:

- calls `find_package(bouffalo_sdk REQUIRED HINTS $ENV{BL_SDK_BASE})`
- adds include paths for BLE, WiFi, lwIP, and async events
- sets `main.c` as the app entry file with `sdk_set_main_file(main.c)`

`defconfig` is the project build configuration overlay.

It starts from the SDK WiFi defaults:

```make
-include $(BL_SDK_BASE)/examples/wifi/defconfig
```

Then it enables the Bluetooth pieces used by this app:

```make
CONFIG_BLUETOOTH = y
CONFIG_RF = y
CONFIG_BTBLECONTROLLER_LIB = ble1m0s1bredr0
CONFIG_BFLB_BLE = y
CONFIG_BT_CONN = 1
```

## 4. SDK Files To Keep Open

Use these SDK files as the reference while reading this project:

- `bouffalo_sdk/examples/wifi/sta/wifi_http/main.c`
- `bouffalo_sdk/examples/wifi/sta/wifi_tcp/main.c`
- `bouffalo_sdk/examples/wifi/coex/wifi_ble/main.c`
- `bouffalo_sdk/examples/wifi/sta/smartconfig_softap/main.c`
- `bouffalo_sdk/examples/btble/peripheral/main.c`
- `bouffalo_sdk/examples/btble/peripheral/ble_tp_svc.c`
- `bouffalo_sdk/examples/btble/peripheral/README.md`
- `bouffalo_sdk/examples/wifi/defconfig`

The point of this firmware is to make those examples easier to understand by putting their patterns into one board demo.

## 5. Boot Flow

`main()` starts the board in this order:

1. `board_init()` initializes board-level SDK support
2. `rgb_led_init()` configures the LED GPIO pins
3. `wifi_led_disconnected()` sets the first visible status
4. `rfparam_init(0, NULL, 0)` loads RF calibration/configuration
5. `tcpip_init(NULL, NULL)` initializes lwIP before WiFi networking is used
6. `xTaskCreate(wifi_start_firmware_task, ...)` starts WiFi firmware setup
7. `xTaskCreate(ble_start_task, ...)` starts BLE setup
8. `xTaskCreate(wifi_reconnect_task, ...)` starts station reconnect handling
9. `xTaskCreate(dht11_task, ...)` starts sensor polling
10. `vTaskStartScheduler()` hands control to FreeRTOS

This mirrors the SDK examples: initialize board/RF/network first, create startup tasks, then let events drive the rest.

## 6. WiFi Station Mode

The WiFi station path is based on these SDK examples:

- `examples/wifi/sta/wifi_http/main.c`
- `examples/wifi/sta/wifi_tcp/main.c`
- `examples/wifi/coex/wifi_ble/main.c`

Those examples use this pattern:

```c
async_register_event_filter(EV_WIFI, wifi_event_handler, NULL);
wifi_task_create();
fhost_init();
```

This project uses the same startup pattern in `wifi_start_firmware_task()`.

The event flow is:

- `CODE_WIFI_ON_INIT_DONE` means WiFi firmware init is done
- the app calls `wifi_mgmr_task_start()`
- `CODE_WIFI_ON_MGMR_DONE` means the WiFi manager is ready
- the app calls `wifi_mgmr_sta_quickconnect()`
- `CODE_WIFI_ON_CONNECTED` means association succeeded
- `CODE_WIFI_ON_GOT_IP` means DHCP/IP setup succeeded
- the app starts the HTTP server after it has an IP

The actual connect call is:

```c
wifi_mgmr_sta_quickconnect(wifi_ssid,
                           wifi_password[0] != '\0' ? wifi_password : NULL,
                           0,
                           0);
```

Why this matters: calling WiFi connect too early is unreliable. The SDK examples wait for the manager-ready event, so this project does too.

## 7. WiFi Reconnect Task

The reconnect task is not a separate SDK example feature. It is added here to make testing easier.

The flow is simple:

- `CODE_WIFI_ON_DISCONNECT` notifies `wifi_reconnect_task`
- the task waits 3 seconds
- if AP hotspot mode is not active, it calls `wifi_mgmr_sta_quickconnect()` again

This makes the board more forgiving while you test signal quality, AP settings, or power cycles.

## 8. AP Hotspot Mode

The hotspot code is based on this SDK example:

- `examples/wifi/sta/smartconfig_softap/main.c`

The SDK example starts AP mode like this:

```c
wifi_mgmr_sta_enable();
wifi_interface_t wifi_if = wifi_mgmr_ap_enable();
wifi_mgmr_ap_start(wifi_if, AP_SSID, 0, AP_PASSWD, AP_CHANNEL);
```

This project uses the newer parameter-struct form already available in the linked WiFi manager library:

```c
wifi_mgmr_ap_params_t config = {0};
config.ssid = "BL616_HOTSPOT";
config.key = "12345678";
config.akm = "WPA2";
config.channel = 6;
config.use_ipcfg = true;
config.use_dhcpd = true;
config.start = 100;
config.limit = 10;
config.ap_ipaddr = ipaddr_addr("192.168.4.1");
config.ap_mask = ipaddr_addr("255.255.255.0");
config.hidden_ssid = false;
wifi_mgmr_ap_start(&config);
```

The dashboard calls `/api/hotspot` to start it and `/api/hotspot_stop` to stop it.

When hotspot mode is active:

- JSON state reports SSID as `BL616_HOTSPOT`
- JSON state reports IP as `192.168.4.1`
- `wifi_mgmr_ap_sta_info_get()` is used to list connected station MAC addresses
- reconnect attempts to the normal WiFi network are skipped

When hotspot mode stops:

- the app calls `wifi_mgmr_ap_stop()`
- `is_hotspot_mode` is cleared
- the reconnect task is notified so station mode can resume

This mode is intentionally simple. It is a learning switch for AP behavior, DHCP, and mixed station/AP state.

## 9. HTTP Server And Frontend

The HTTP server uses lwIP netconn APIs directly:

```c
netconn_new(NETCONN_TCP);
netconn_bind(conn, IP_ADDR_ANY, HTTP_SERVER_PORT);
netconn_listen(conn);
netconn_accept(conn, &newconn);
netconn_recv(client, &inbuf);
```

Routes:

- `/` serves the HTML dashboard
- `/api/state` returns JSON state
- `/api/hotspot` starts AP hotspot mode
- `/api/hotspot_stop` stops AP hotspot mode
- `/api/set/<color>/<0|1>` changes LED state
- `/api/ble_push` sends the latest sensor value over BLE notify
- `/api/ble_start` restarts BLE advertising

The web page is intentionally embedded as a string in `main.c`. That keeps the project self-contained and makes it easy to see how HTTP routes affect firmware state.

## 10. BLE Startup

BLE startup is based on these SDK examples:

- `examples/btble/peripheral/main.c`
- `examples/wifi/coex/wifi_ble/main.c`

The SDK peripheral example uses this BL616 path:

```c
btble_controller_init(configMAX_PRIORITIES - 1);
hci_driver_init();
bt_enable(bt_enable_cb);
```

This project uses the same flow in `ble_start_task()`.

After `bt_enable()` completes, `ble_enable_cb()` does this:

- sets the BLE device name with `bt_set_name(BLE_DEVICE_NAME)`
- registers connection callbacks with `bt_conn_cb_register()`
- registers the custom GATT service with `bt_gatt_service_register()`
- generates the first DHT11 sensor payload
- starts advertising with `bt_le_adv_start()`

The advertised name is:

```text
BL616 RGB Binky
```

The advertising options are intentionally close to the SDK peripheral example:

```c
BT_LE_ADV_OPT_CONNECTABLE | BT_LE_ADV_OPT_USE_NAME | BT_LE_ADV_OPT_ONE_TIME
```

## 11. BLE GATT Service

The custom GATT layout is based on:

- `examples/btble/peripheral/ble_tp_svc.c`

The SDK example shows this structure:

```c
BT_GATT_PRIMARY_SERVICE(...)
BT_GATT_CHARACTERISTIC(...)
BT_GATT_CCC(...)
struct bt_gatt_service service = BT_GATT_SERVICE(attrs);
bt_gatt_service_register(&service);
```

This project uses the same pattern, but with a smaller sensor service.

Service UUID:

```text
4d1a0001-8e2c-4b52-9b78-2b0b1f2a0001
```

Characteristics:

- `4d1a0002-8e2c-4b52-9b78-2b0b1f2a0001` write trigger
- `4d1a0003-8e2c-4b52-9b78-2b0b1f2a0001` read/notify sensor data

Sensor payload format:

```text
T=16.30,H=52.10
```

Behavior:

- reading the data characteristic refreshes the DHT11 snapshot string
- writing any byte to the trigger characteristic refreshes and notifies
- enabling CCC notify sends the current value immediately
- disconnecting clears the stored BLE connection and restarts advertising

## 12. DHT11 Sensor

The DHT11 is connected to:

```c
#define DHT11_PIN GPIO_PIN_3
```

The protocol is timing-based, so the firmware bit-bangs it with GPIO and microsecond timing.

Read sequence:

1. drive the line low for at least 18 ms
2. drive high for 20 to 40 us
3. switch the pin to input with pull-up
4. wait for the DHT11 response low pulse
5. wait for the DHT11 response high pulse
6. read 40 data bits
7. use high-pulse width to distinguish `0` from `1`
8. verify checksum

The sensor state is shared by HTTP and BLE, so this project stores it through small critical-section helpers:

```c
dht11_store(...);
dht11_load(...);
```

That prevents one task from reading half-updated temperature/humidity values while another task is writing them.

## 13. GPIO And LEDs

Pin map used by this board wiring:

- `IO1` red LED
- `IO30` green LED
- `IO0` blue LED
- `IO29` white LED
- `IO27` warm LED
- `IO3` DHT11 data

The LEDs are controlled with `bflb_gpio_init()`, `bflb_gpio_set()`, and `bflb_gpio_reset()`.

In this project, the LED helper functions use these meanings:

- red means disconnected
- blue means connecting
- green means connected
- red plus green means reconnecting

The web UI can also toggle the five LED channels manually.

## 14. How WiFi And BLE Coexist Here

The useful SDK reference is:

- `examples/wifi/coex/wifi_ble/main.c`

That example shows the two stacks being started as separate FreeRTOS tasks after board/RF setup.

This project follows the same idea:

- WiFi gets `wifi_start_firmware_task`
- BLE gets `ble_start_task`
- both are started from `main()` before `vTaskStartScheduler()`
- both depend on `rfparam_init()` having succeeded first

The important lesson is that WiFi and BLE are not initialized by one magic call. The board starts RF support, then each wireless stack brings up its own controller/host path.

## 15. Reading Order

Read the project in this order:

1. `README.md` for how to build, flash, and test
2. `defconfig` to see which SDK defaults and BLE features are enabled
3. `CMakeLists.txt` to see include paths and app registration
4. `main.c` from top to bottom
5. `examples/wifi/sta/wifi_http/main.c` to compare WiFi startup
6. `examples/wifi/coex/wifi_ble/main.c` to compare WiFi and BLE together
7. `examples/wifi/sta/smartconfig_softap/main.c` to compare AP mode
8. `examples/btble/peripheral/main.c` to compare BLE startup
9. `examples/btble/peripheral/ble_tp_svc.c` to compare GATT service layout

## 16. What To Notice In The SDK

The SDK examples are mostly small patterns, not complete apps.

This project combines them:

- WiFi task/event startup from `wifi_http` and `wifi_tcp`
- WiFi plus BLE task split from `wifi_ble`
- AP startup idea from `smartconfig_softap`
- BLE startup and advertising from `btble/peripheral/main.c`
- GATT service shape from `btble/peripheral/ble_tp_svc.c`
- WiFi defaults from `examples/wifi/defconfig`

That is why this firmware is useful as a learning board project: it lets you see how the examples connect to each other on the same BL616 board.

## 17. Things To Improve Later

Good follow-up experiments:

- move WiFi credentials out of `main.c`
- rename the BLE device to match the board instead of the chip
- make the AP password configurable
- add a route to scan nearby WiFi networks
- split the HTML into a separate generated header
- add a small serial command shell
- turn the DHT11 code into its own driver file
- compare this against another BL616 board target

Those are intentionally left out for now so the core SDK flow stays easy to read.
