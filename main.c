#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "FreeRTOS.h"
#include "task.h"
#include "timers.h"

#include <lwip/api.h>
#include <lwip/err.h>
#include <lwip/ip4_addr.h>
#include <lwip/netbuf.h>
#include <lwip/tcpip.h>

#include "board.h"
#include "bflb_gpio.h"
#include "bflb_mtimer.h"
#include "rfparam_adapter.h"

#include "bluetooth.h"
#include "conn.h"
#include "gatt.h"
#include "bt_uuid.h"
#include "btble_lib_api.h"
#include "bl616_glb.h"
#include "hci_driver.h"

#include "fhost_api.h"
#include "wifi_mgmr.h"
#include "wifi_mgmr_ext.h"
#include "async_event.h"

/* Edit these directly in source. */
static char wifi_ssid[] = "************";
static char wifi_password[] = "************";


#define RED_LED_PIN   GPIO_PIN_1
#define GREEN_LED_PIN GPIO_PIN_30
#define BLUE_LED_PIN  GPIO_PIN_0
#define WHITE_LED_PIN GPIO_PIN_29
#define WARM_LED_PIN  GPIO_PIN_27
#define DHT11_PIN     GPIO_PIN_3

#define HTTP_SERVER_PORT 80

static struct bflb_device_s *gpio;
static volatile bool http_server_started;
static TaskHandle_t wifi_reconnect_handle = NULL;

static bool led_state_r = false;
static bool led_state_g = false;
static bool led_state_b = false;
static bool led_state_w = false;
static bool led_state_ww = false;
static bool is_hotspot_mode = false;

static volatile int current_temp_int = 0;
static volatile int current_temp_dec = 0;
static volatile int current_hum_int = 0;
static volatile int current_hum_dec = 0;
static volatile bool dht11_valid = false;

static void dht11_store(int ti, int td, int hi, int hd, bool valid)
{
    taskENTER_CRITICAL();
    current_temp_int = ti;
    current_temp_dec = td;
    current_hum_int = hi;
    current_hum_dec = hd;
    dht11_valid = valid;
    taskEXIT_CRITICAL();
}

static void dht11_load(int *ti, int *td, int *hi, int *hd, bool *valid)
{
    taskENTER_CRITICAL();
    *ti = current_temp_int;
    *td = current_temp_dec;
    *hi = current_hum_int;
    *hd = current_hum_dec;
    *valid = dht11_valid;
    taskEXIT_CRITICAL();
}

static struct bt_conn *ble_conn;
static bool ble_notify_enabled;
static uint8_t ble_sensor_value[32];
static size_t ble_sensor_len;
static void ble_start_adv(void);

#define BLE_DEVICE_NAME "BL616 RGB Binky"

#define BT_UUID_SVC_SENSOR       BT_UUID_DECLARE_128(BT_UUID_128_ENCODE(0x4d1a0001, 0x8e2c, 0x4b52, 0x9b78, 0x2b0b1f2a0001))
#define BT_UUID_CHAR_SENSOR_CTL  BT_UUID_DECLARE_128(BT_UUID_128_ENCODE(0x4d1a0002, 0x8e2c, 0x4b52, 0x9b78, 0x2b0b1f2a0001))
#define BT_UUID_CHAR_SENSOR_DATA BT_UUID_DECLARE_128(BT_UUID_128_ENCODE(0x4d1a0003, 0x8e2c, 0x4b52, 0x9b78, 0x2b0b1f2a0001))

enum {
    SENSOR_ATTR_DATA_VALUE_INDEX = 4,
};

static ssize_t sensor_data_read(struct bt_conn *conn, const struct bt_gatt_attr *attr,
                                void *buf, u16_t len, u16_t offset);
static ssize_t sensor_ctl_write(struct bt_conn *conn, const struct bt_gatt_attr *attr,
                                const void *buf, u16_t len, u16_t offset, u8_t flags);
static void sensor_ccc_changed(const struct bt_gatt_attr *attr, u16_t value);

static struct bt_gatt_attr sensor_attrs[] = {
    BT_GATT_PRIMARY_SERVICE(BT_UUID_SVC_SENSOR),
    BT_GATT_CHARACTERISTIC(BT_UUID_CHAR_SENSOR_CTL,
                           BT_GATT_CHRC_WRITE | BT_GATT_CHRC_WRITE_WITHOUT_RESP,
                           BT_GATT_PERM_WRITE,
                           NULL, sensor_ctl_write, NULL),
    BT_GATT_CHARACTERISTIC(BT_UUID_CHAR_SENSOR_DATA,
                           BT_GATT_CHRC_READ | BT_GATT_CHRC_NOTIFY,
                           BT_GATT_PERM_READ,
                           sensor_data_read, NULL, NULL),
    BT_GATT_CCC(sensor_ccc_changed, BT_GATT_PERM_READ | BT_GATT_PERM_WRITE),
};

static struct bt_gatt_service sensor_service = BT_GATT_SERVICE(sensor_attrs);

static void ble_update_sensor_value(void)
{
    int ti = 0, td = 0, hi = 0, hd = 0;
    bool valid = false;

    dht11_load(&ti, &td, &hi, &hd, &valid);
    ble_sensor_len = (size_t)snprintf((char *)ble_sensor_value, sizeof(ble_sensor_value),
                                      "T=%d.%02d,H=%d.%02d",
                                      valid ? ti : 0,
                                      valid ? td : 0,
                                      valid ? hi : 0,
                                      valid ? hd : 0);
}

static void ble_send_sensor_notify(void)
{
    if (ble_conn != NULL && ble_notify_enabled) {
        bt_gatt_notify(ble_conn, &sensor_attrs[SENSOR_ATTR_DATA_VALUE_INDEX], ble_sensor_value, ble_sensor_len);
    }
}

static ssize_t sensor_data_read(struct bt_conn *conn, const struct bt_gatt_attr *attr,
                                void *buf, u16_t len, u16_t offset)
{
    ble_update_sensor_value();
    return bt_gatt_attr_read(conn, attr, buf, len, offset, ble_sensor_value, ble_sensor_len);
}

static ssize_t sensor_ctl_write(struct bt_conn *conn, const struct bt_gatt_attr *attr,
                                const void *buf, u16_t len, u16_t offset, u8_t flags)
{
    ARG_UNUSED(attr);
    ARG_UNUSED(offset);
    ARG_UNUSED(flags);

    if (len > 0) {
        ble_update_sensor_value();
        ble_send_sensor_notify();
    }

    return len;
}

static void sensor_ccc_changed(const struct bt_gatt_attr *attr, u16_t value)
{
    ARG_UNUSED(attr);
    ble_notify_enabled = (value == BT_GATT_CCC_NOTIFY);
    if (ble_notify_enabled) {
        ble_update_sensor_value();
        ble_send_sensor_notify();
    }
}

static void ble_connected(struct bt_conn *conn, u8_t err)
{
    if (err) {
        return;
    }

    ble_conn = bt_conn_ref(conn);
}

static void ble_disconnected(struct bt_conn *conn, u8_t reason)
{
    ARG_UNUSED(reason);

    if (ble_conn != NULL) {
        bt_conn_unref(ble_conn);
        ble_conn = NULL;
    }

    ble_notify_enabled = false;
    ble_start_adv();
}

static struct bt_conn_cb ble_conn_callbacks = {
    .connected = ble_connected,
    .disconnected = ble_disconnected,
};

static void ble_start_adv(void)
{
    struct bt_le_adv_param param;
    int err;
    struct bt_data ad[1] = {
        BT_DATA_BYTES(BT_DATA_FLAGS, BT_LE_AD_NO_BREDR | BT_LE_AD_GENERAL)
    };
    struct bt_data sd[1] = {
        BT_DATA_BYTES(BT_DATA_MANUFACTURER_DATA, 'B', 'L', '6', '1', '6')
    };

    memset(&param, 0, sizeof(param));
    param.id = BT_ID_DEFAULT;
    param.options = BT_LE_ADV_OPT_CONNECTABLE | BT_LE_ADV_OPT_USE_NAME | BT_LE_ADV_OPT_ONE_TIME;
    param.interval_min = BT_GAP_ADV_FAST_INT_MIN_2;
    param.interval_max = BT_GAP_ADV_FAST_INT_MAX_2;

    err = bt_le_adv_start(&param, ad, ARRAY_SIZE(ad), sd, ARRAY_SIZE(sd));
    printf("BLE adv start ret=%d\r\n", err);
}

static void ble_restart_adv(void)
{
    int err = bt_le_adv_stop();
    printf("BLE adv stop ret=%d\r\n", err);
    ble_start_adv();
}

static void ble_enable_cb(int err)
{
    if (err != 0) {
        printf("BLE enable failed: %d\r\n", err);
        return;
    }

    printf("BLE enabled\r\n");
    bt_set_name(BLE_DEVICE_NAME);
    bt_conn_cb_register(&ble_conn_callbacks);
    bt_gatt_service_register(&sensor_service);
    ble_update_sensor_value();
    ble_start_adv();
    printf("BLE advertising started as '%s'\r\n", BLE_DEVICE_NAME);
}

static void ble_start_task(void *param)
{
    ARG_UNUSED(param);

    printf("Starting BLE stack\r\n");
    btble_controller_init(configMAX_PRIORITIES - 1);
    hci_driver_init();
    bt_enable(ble_enable_cb);
    vTaskDelete(NULL);
}

static int dht11_read(int *temp_int, int *temp_dec, int *hum_int, int *hum_dec)
{
    uint8_t data[5] = {0};
    uint64_t t0;
    
    /* ---- Start signal per datasheet ----
     * 1. MCU pulls data line LOW for at least 18ms
     * 2. MCU pulls data line HIGH for 20-40us
     * 3. MCU releases line (switches to input with pull-up)
     * 4. DHT11 responds with 80us LOW + 80us HIGH
     */
    bflb_gpio_init(gpio, DHT11_PIN, GPIO_OUTPUT | GPIO_PULLUP | GPIO_SMT_EN | GPIO_DRV_1);
    bflb_gpio_reset(gpio, DHT11_PIN);
    vTaskDelay(pdMS_TO_TICKS(20)); // >18ms low
    bflb_gpio_set(gpio, DHT11_PIN);
    bflb_mtimer_delay_us(30); // 20-40us high
    
    // Switch to input — pull-up keeps line high until DHT11 responds
    bflb_gpio_init(gpio, DHT11_PIN, GPIO_INPUT | GPIO_PULLUP | GPIO_SMT_EN);
    
    taskENTER_CRITICAL();
    
    // Wait for DHT11 to pull low (response: 80us low)
    t0 = bflb_mtimer_get_time_us();
    while(bflb_gpio_read(gpio, DHT11_PIN)) {
        if(bflb_mtimer_get_time_us() - t0 > 1000) { taskEXIT_CRITICAL(); return -1; }
    }
    // Wait for the response high pulse to finish
    t0 = bflb_mtimer_get_time_us();
    while(!bflb_gpio_read(gpio, DHT11_PIN)) {
        if(bflb_mtimer_get_time_us() - t0 > 1000) { taskEXIT_CRITICAL(); return -2; }
    }
    // Wait for the first data-bit low pulse to begin
    t0 = bflb_mtimer_get_time_us();
    while(bflb_gpio_read(gpio, DHT11_PIN)) {
        if(bflb_mtimer_get_time_us() - t0 > 1000) { taskEXIT_CRITICAL(); return -3; }
    }
    /* ---- Read 40 data bits ----
     * Each bit: 50us LOW (start) then HIGH for:
     *   26-28us = logic 0
     *   ~70us   = logic 1
     * Threshold at 40us to distinguish 0 from 1.
     */
    for(int i = 0; i < 40; i++) {
        // Wait for pin to go high (50us low start pulse)
        t0 = bflb_mtimer_get_time_us();
        while(!bflb_gpio_read(gpio, DHT11_PIN)) {
            if(bflb_mtimer_get_time_us() - t0 > 1000) { taskEXIT_CRITICAL(); return -4; }
        }
        
        // Measure how long it stays high
        t0 = bflb_mtimer_get_time_us();
        while(bflb_gpio_read(gpio, DHT11_PIN)) {
            if(bflb_mtimer_get_time_us() - t0 > 1000) { taskEXIT_CRITICAL(); return -5; }
        }
        
        uint32_t high_time = (uint32_t)(bflb_mtimer_get_time_us() - t0);
        
        if(high_time > 40) {
            data[i/8] |= (1 << (7 - (i%8)));
        }
    }
    
    taskEXIT_CRITICAL();
    
    /* ---- Verify checksum ----
     * data[0] = humidity integer
     * data[1] = humidity decimal
     * data[2] = temperature integer
     * data[3] = temperature decimal
     * data[4] = checksum (lower 8 bits of sum of data[0..3])
     */
    uint8_t sum = data[0] + data[1] + data[2] + data[3];
    if (data[4] != sum) {
        return -6;
    }
    
    // Reject all-zero reads (dead bus passes checksum trivially)
    if (data[0] == 0 && data[2] == 0) {
        return -7;
    }
    
    *hum_int  = data[0];
    *hum_dec  = data[1];
    *temp_int = data[2];
    *temp_dec = data[3];
    return 0;
}

static void dht11_task(void *param)
{
    (void)param;
    int ti, td, hi, hd;
    
    // Wait 1 second after power-up for DHT11 to stabilize (per datasheet)
    vTaskDelay(pdMS_TO_TICKS(1000));
    
    while (1) {
        if (dht11_read(&ti, &td, &hi, &hd) == 0) {
            dht11_store(ti, td, hi, hd, true);
        }
        vTaskDelay(pdMS_TO_TICKS(2000));
    }
}

static void leds_update(void)
{
    if(led_state_r) bflb_gpio_set(gpio, RED_LED_PIN);
    else bflb_gpio_reset(gpio, RED_LED_PIN);

    if(led_state_g) bflb_gpio_set(gpio, GREEN_LED_PIN);
    else bflb_gpio_reset(gpio, GREEN_LED_PIN);

    if(led_state_b) bflb_gpio_set(gpio, BLUE_LED_PIN);
    else bflb_gpio_reset(gpio, BLUE_LED_PIN);

    if(led_state_w) bflb_gpio_set(gpio, WHITE_LED_PIN);
    else bflb_gpio_reset(gpio, WHITE_LED_PIN);

    if(led_state_ww) bflb_gpio_set(gpio, WARM_LED_PIN);
    else bflb_gpio_reset(gpio, WARM_LED_PIN);
}

static void rgb_led_init(void)
{
    gpio = bflb_device_get_by_name("gpio");

    bflb_gpio_init(gpio, RED_LED_PIN, GPIO_OUTPUT | GPIO_PULLUP);
    bflb_gpio_init(gpio, GREEN_LED_PIN, GPIO_OUTPUT | GPIO_PULLUP);
    bflb_gpio_init(gpio, BLUE_LED_PIN, GPIO_OUTPUT | GPIO_PULLUP);
    bflb_gpio_init(gpio, WHITE_LED_PIN, GPIO_OUTPUT | GPIO_PULLUP);
    bflb_gpio_init(gpio, WARM_LED_PIN, GPIO_OUTPUT | GPIO_PULLUP);

    bflb_gpio_reset(gpio, RED_LED_PIN);
    bflb_gpio_reset(gpio, GREEN_LED_PIN);
    bflb_gpio_reset(gpio, BLUE_LED_PIN);
    bflb_gpio_reset(gpio, WHITE_LED_PIN);
    bflb_gpio_reset(gpio, WARM_LED_PIN);

    leds_update();
}

static void wifi_led_disconnected(void) { led_state_r = true; led_state_g = false; led_state_b = false; leds_update(); }
static void wifi_led_connecting(void)   { led_state_r = false; led_state_g = false; led_state_b = true; leds_update(); }
static void wifi_led_retrying(void)     { led_state_r = true; led_state_g = true; led_state_b = false; leds_update(); }
static void wifi_led_connected(void)    { led_state_r = false; led_state_g = true; led_state_b = false; leds_update(); }

static const char html_page[] = 
"<!DOCTYPE html><html lang=\"en\"><head><meta charset=\"UTF-8\"><meta name=\"viewport\" content=\"width=device-width, initial-scale=1.0\"><title>BL616 Smart Hub</title>"
"<style>"
":root{--bg:#0f172a;--card:rgba(30,41,59,0.7);--text:#f8fafc;--accent:#3b82f6;}"
"body{margin:0;padding:20px;font-family:'Inter',system-ui,sans-serif;background:var(--bg);background-image:radial-gradient(circle at top right,#1e1b4b,#0f172a);color:var(--text);min-height:100vh;}"
".container{max-width:800px;margin:0 auto;}"
".header{text-align:center;margin-bottom:40px;}"
".header h1{font-size:2.5rem;margin:0;background:linear-gradient(to right,#38bdf8,#818cf8);-webkit-background-clip:text;-webkit-text-fill-color:transparent;}"
".header p{color:#94a3b8;}"
".grid{display:grid;grid-template-columns:repeat(auto-fit,minmax(300px,1fr));gap:24px;}"
".card{background:var(--card);backdrop-filter:blur(12px);border:1px solid rgba(255,255,255,0.08);border-radius:24px;padding:24px;box-shadow:0 20px 40px rgba(0,0,0,0.3);}"
".card h2{margin-top:0;font-size:1.2rem;color:#e2e8f0;display:flex;align-items:center;gap:8px;}"
".stats{display:flex;gap:16px;margin-top:20px;}"
".stat-box{flex:1;background:rgba(0,0,0,0.2);padding:16px;border-radius:16px;text-align:center;border:1px solid rgba(255,255,255,0.05);}"
".stat-val{font-size:2rem;font-weight:700;margin:8px 0;color:#38bdf8;}"
".stat-label{font-size:0.85rem;color:#94a3b8;text-transform:uppercase;letter-spacing:1px;}"
".toggles{display:flex;flex-direction:column;gap:16px;margin-top:20px;}"
".toggle-row{display:flex;justify-content:space-between;align-items:center;padding:12px 16px;background:rgba(0,0,0,0.2);border-radius:12px;}"
".toggle-name{font-weight:500;display:flex;align-items:center;gap:12px;}"
".dot{width:12px;height:12px;border-radius:50%;box-shadow:0 0 10px currentColor;}"
".dot.red{color:#ef4444;background:#ef4444;}.dot.green{color:#22c55e;background:#22c55e;}.dot.blue{color:#3b82f6;background:#3b82f6;}.dot.white{color:#f8fafc;background:#f8fafc;}.dot.warm{color:#facc15;background:#facc15;}"
".switch{position:relative;display:inline-block;width:50px;height:28px;}"
".switch input{opacity:0;width:0;height:0;}"
".slider{position:absolute;cursor:pointer;top:0;left:0;right:0;bottom:0;background-color:#334155;transition:.4s;border-radius:34px;}"
".slider:before{position:absolute;content:\"\";height:20px;width:20px;left:4px;bottom:4px;background-color:white;transition:.3s;border-radius:50%;}"
"input:checked+.slider{background-color:#3b82f6;}"
"input:checked+.slider:before{transform:translateX(22px);}"
".network-info{display:flex;flex-wrap:wrap;justify-content:center;align-items:center;gap:24px;margin-bottom:24px;font-size:0.9rem;color:#cbd5e1;}"
".badge{background:rgba(34,197,94,0.2);color:#4ade80;padding:4px 10px;border-radius:12px;border:1px solid rgba(34,197,94,0.3);}"
".btn-hotspot{background:var(--accent);border:none;color:#fff;padding:6px 14px;border-radius:12px;cursor:pointer;font-weight:600;font-size:0.85rem;box-shadow:0 0 10px rgba(59,130,246,0.5);transition:.2s;}"
".btn-hotspot:hover{background:#2563eb;transform:scale(1.05);}"
"</style></head><body><div class=\"container\">"
"<div class=\"header\"><h1>BL616 Smart Hub</h1><p>Real-time Environment & Lighting</p></div>"
"<div class=\"network-info\"><div id=\"status-badge\" class=\"badge\">Loading...</div><div>SSID: <span id=\"ssid\">--</span></div><div>IP: <span id=\"ip\">--</span></div>"
"<button id=\"btn-hotspot\" onclick=\"th()\" class=\"btn-hotspot\">Start Hotspot</button><button id=\"btn-ble\" onclick=\"tb()\" class=\"btn-hotspot\">Send BLE Update</button><button id=\"btn-ble-start\" onclick=\"ts()\" class=\"btn-hotspot\">Start BLE</button></div>"
"<div id=\"stas-container\" style=\"display:none;width:100%;text-align:center;font-size:0.85rem;color:#94a3b8;margin-top:-15px;margin-bottom:20px;\">Connected Devices: <span id=\"stas\" style=\"color:#fff;font-weight:600;\">None</span></div>"
"<div class=\"grid\">"
"<div class=\"card\"><h2>\xE2\x98\xA8\xEF\xB8\x8F Environment (DHT11)</h2>"
"<div class=\"stats\">"
"<div class=\"stat-box\"><div class=\"stat-label\">Temperature</div><div class=\"stat-val\" id=\"temp\">--&deg;C</div></div>"
"<div class=\"stat-box\"><div class=\"stat-label\">Humidity</div><div class=\"stat-val\" id=\"hum\">--%</div></div>"
"</div></div>"
"<div class=\"card\"><h2>\xF0\x9F\x92\xA1 Lighting Control</h2><div class=\"toggles\">"
"<div class=\"toggle-row\"><div class=\"toggle-name\"><div class=\"dot red\"></div> Red LED</div><label class=\"switch\"><input type=\"checkbox\" id=\"led-red\" onchange=\"t('red',this.checked)\"><span class=\"slider\"></span></label></div>"
"<div class=\"toggle-row\"><div class=\"toggle-name\"><div class=\"dot green\"></div> Green LED</div><label class=\"switch\"><input type=\"checkbox\" id=\"led-green\" onchange=\"t('green',this.checked)\"><span class=\"slider\"></span></label></div>"
"<div class=\"toggle-row\"><div class=\"toggle-name\"><div class=\"dot blue\"></div> Blue LED</div><label class=\"switch\"><input type=\"checkbox\" id=\"led-blue\" onchange=\"t('blue',this.checked)\"><span class=\"slider\"></span></label></div>"
"<div class=\"toggle-row\"><div class=\"toggle-name\"><div class=\"dot white\"></div> White LED</div><label class=\"switch\"><input type=\"checkbox\" id=\"led-white\" onchange=\"t('white',this.checked)\"><span class=\"slider\"></span></label></div>"
"<div class=\"toggle-row\"><div class=\"toggle-name\"><div class=\"dot warm\"></div> Warm LED</div><label class=\"switch\"><input type=\"checkbox\" id=\"led-warm\" onchange=\"t('warm',this.checked)\"><span class=\"slider\"></span></label></div>"
"</div></div></div></div>"
"<script>"
"function th(){let is_stop=document.getElementById('btn-hotspot').innerText.includes('Stop');"
"fetch(is_stop?'/api/hotspot_stop':'/api/hotspot').then(()=>setTimeout(p, 1000));}"
"function tb(){fetch('/api/ble_push').then(()=>setTimeout(p, 500));}"
"function ts(){fetch('/api/ble_start').then(()=>setTimeout(p, 500));}"
"function t(c,s){fetch(`/api/set/${c}/${s?1:0}`).then(r=>r.json()).then(u);}"
"function u(d){"
"if(d.temp_int!==undefined){document.getElementById('temp').innerHTML=`${d.temp_int}.${d.temp_dec}&deg;C`;document.getElementById('hum').innerHTML=`${d.hum_int}.${d.hum_dec}%`;}"
"document.getElementById('ssid').innerText=d.ssid||'--';document.getElementById('ip').innerText=d.ip||'--';"
"document.getElementById('status-badge').innerText=d.ip?'Connected':'Offline';"
"let b=document.getElementById('btn-hotspot');if(b)b.innerText=d.hotspot?'Stop Hotspot':'Start Hotspot';"
"let sc=document.getElementById('stas-container');if(sc)sc.style.display=d.hotspot?'block':'none';"
"let s=document.getElementById('stas');if(s)s.innerText=(d.stas&&d.stas.length)?d.stas.join(', '):'None';"
"['red','green','blue','white','warm'].forEach(c=>{"
"if(d.leds&&d.leds[c]!==undefined){let e=document.getElementById('led-'+c);if(e)e.checked=!!d.leds[c];}"
"});"
"}"
"function p(){fetch('/api/state').then(r=>r.json()).then(u).catch(console.error);}"
"p();setInterval(p,2000);"
"</script></body></html>";

static void send_json_state(struct netconn *conn)
{
    wifi_mgmr_connect_ind_stat_info_t info;
    uint32_t ip = 0, mask = 0, gw = 0;
    ip4_addr_t ip_addr;
    char ip_str[16] = "";
    char ssid_str[33] = "";

    char stas_json[128] = "[]";
    int ti = 0, td = 0, hi = 0, hd = 0;
    bool valid = false;

    memset(&info, 0, sizeof(info));
    if (is_hotspot_mode) {
        snprintf(ssid_str, sizeof(ssid_str), "BL616_HOTSPOT");
        snprintf(ip_str, sizeof(ip_str), "192.168.4.1");
        
        char stas_buf[128] = "[";
        bool first = true;
        for (int i = 0; i < 10; i++) {
            struct wifi_sta_basic_info sta_info;
            memset(&sta_info, 0, sizeof(sta_info));
            if (wifi_mgmr_ap_sta_info_get(&sta_info, i) == 0 && sta_info.is_used && sta_info.sta_idx != 0xef) {
                if (!first) strcat(stas_buf, ",");
                char mac_str[24];
                snprintf(mac_str, sizeof(mac_str), "\"%02X:%02X:%02X:%02X:%02X:%02X\"", 
                         sta_info.sta_mac[0], sta_info.sta_mac[1], sta_info.sta_mac[2],
                         sta_info.sta_mac[3], sta_info.sta_mac[4], sta_info.sta_mac[5]);
                strcat(stas_buf, mac_str);
                first = false;
            }
        }
        strcat(stas_buf, "]");
        snprintf(stas_json, sizeof(stas_json), "%s", stas_buf);
    } else {
        if (wifi_mgmr_sta_connect_ind_stat_get(&info) == 0 && info.ssid[0] != '\0') {
            snprintf(ssid_str, sizeof(ssid_str), "%s", info.ssid);
        }
        if (wifi_sta_ip4_addr_get(&ip, &mask, &gw, NULL) == 0 && ip != 0) {
            ip_addr.addr = ip;
            snprintf(ip_str, sizeof(ip_str), "%s", ip4addr_ntoa(&ip_addr));
        }
    }

    dht11_load(&ti, &td, &hi, &hd, &valid);

    char body[512];
    snprintf(body, sizeof(body), 
             "{\"ssid\":\"%s\",\"ip\":\"%s\",\"hotspot\":%d,\"stas\":%s,\"temp_int\":%d,\"temp_dec\":%d,\"hum_int\":%d,\"hum_dec\":%d,"
             "\"leds\":{\"red\":%d,\"green\":%d,\"blue\":%d,\"white\":%d,\"warm\":%d}}",
             ssid_str, ip_str, is_hotspot_mode ? 1 : 0, stas_json,
              valid ? ti : 0, valid ? td : 0,
              valid ? hi : 0, valid ? hd : 0,
             led_state_r, led_state_g, led_state_b, led_state_w, led_state_ww);

    char header[256];
    int header_len = snprintf(header, sizeof(header),
                          "HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Type: application/json\r\nContent-Length: %d\r\n\r\n",
                          (int)strlen(body));
    if (header_len > 0) {
        netconn_write(conn, header, header_len, NETCONN_COPY);
        netconn_write(conn, body, strlen(body), NETCONN_COPY);
    }
}

static void handle_http_client(struct netconn *client)
{
    struct netbuf *inbuf = NULL;
    char *buf;
    u16_t buflen;

    if (netconn_recv(client, &inbuf) == ERR_OK) {
        if (inbuf != NULL) {
            netbuf_data(inbuf, (void **)&buf, &buflen);
            if (buflen >= 14 && strncmp(buf, "GET /api/state", 14) == 0) {
                send_json_state(client);
            } else if (buflen >= 16 && strncmp(buf, "GET /api/ble_push", 16) == 0) {
                ble_update_sensor_value();
                ble_send_sensor_notify();
                char header[] = "HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Type: application/json\r\nContent-Length: 15\r\n\r\n{\"status\":\"ok\"}";
                netconn_write(client, header, strlen(header), NETCONN_COPY);
            } else if (buflen >= 17 && strncmp(buf, "GET /api/ble_start", 17) == 0) {
                ble_restart_adv();
                char header[] = "HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Type: application/json\r\nContent-Length: 15\r\n\r\n{\"status\":\"ok\"}";
                netconn_write(client, header, strlen(header), NETCONN_COPY);
            } else if (buflen >= 21 && strncmp(buf, "GET /api/hotspot_stop", 21) == 0) {
                char header[] = "HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Type: application/json\r\nContent-Length: 15\r\n\r\n{\"status\":\"ok\"}";
                netconn_write(client, header, strlen(header), NETCONN_COPY);
                
                is_hotspot_mode = false;
                wifi_mgmr_ap_stop();
                wifi_led_disconnected();
                
                if (wifi_reconnect_handle != NULL) {
                    xTaskNotifyGive(wifi_reconnect_handle);
                }
            } else if (buflen >= 16 && strncmp(buf, "GET /api/hotspot", 16) == 0) {
                char header[] = "HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Type: application/json\r\nContent-Length: 15\r\n\r\n{\"status\":\"ok\"}";
                netconn_write(client, header, strlen(header), NETCONN_COPY);
                
                is_hotspot_mode = true;
                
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
            } else if (buflen >= 12 && strncmp(buf, "GET /api/set/", 13) == 0) {
                char color[16] = {0};
                int val = 0;
                sscanf(buf + 13, "%15[^/]/%d", color, &val);
                if (strcmp(color, "red") == 0) led_state_r = val;
                if (strcmp(color, "green") == 0) led_state_g = val;
                if (strcmp(color, "blue") == 0) led_state_b = val;
                if (strcmp(color, "white") == 0) led_state_w = val;
                if (strcmp(color, "warm") == 0) led_state_ww = val;
                leds_update();
                send_json_state(client);
            } else if (buflen >= 6 && strncmp(buf, "GET / ", 6) == 0) {
                char header[256];
                int header_len = snprintf(header, sizeof(header),
                    "HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Type: text/html; charset=utf-8\r\nContent-Length: %d\r\n\r\n",
                    (int)strlen(html_page));
                netconn_write(client, header, header_len, NETCONN_COPY);
                netconn_write(client, html_page, strlen(html_page), NETCONN_COPY);
            } else {
                char header[] = "HTTP/1.1 404 Not Found\r\nConnection: close\r\nContent-Length: 0\r\n\r\n";
                netconn_write(client, header, strlen(header), NETCONN_COPY);
            }
            netbuf_delete(inbuf);
        }
    }
    netconn_close(client);
}

static void http_server_task(void *param)
{
    struct netconn *conn = NULL;
    struct netconn *newconn = NULL;

    (void)param;

    conn = netconn_new(NETCONN_TCP);
    if (conn == NULL) {
        printf("HTTP server: netconn_new failed\r\n");
        vTaskDelete(NULL);
    }

    if (netconn_bind(conn, IP_ADDR_ANY, HTTP_SERVER_PORT) != ERR_OK) {
        printf("HTTP server: bind failed\r\n");
        netconn_delete(conn);
        vTaskDelete(NULL);
    }

    netconn_listen(conn);
    printf("HTTP server listening on port %d\r\n", HTTP_SERVER_PORT);

    while (1) {
        if (netconn_accept(conn, &newconn) == ERR_OK) {
            if (newconn != NULL) {
                handle_http_client(newconn);
                netconn_delete(newconn);
            }
        } else {
            vTaskDelay(pdMS_TO_TICKS(10));
        }
    }
}

static void start_http_server(void)
{
    if (http_server_started) {
        return;
    }

    http_server_started = true;
    if (xTaskCreate(http_server_task, "http server", 1536, NULL, 12, NULL) != pdPASS) {
        http_server_started = false;
        printf("HTTP server: task create failed\r\n");
    }
}

/*
 * WiFi event handler — called by the SDK async event system.
 *
 * The correct BL616 WiFi6 boot sequence driven by events is:
 *   1. wifi_task_create()  — starts the MAC SW firmware task
 *   2. fhost_init()        — initialises the firmware host layer
 *   3. SDK fires CODE_WIFI_ON_INIT_DONE
 *   4. We call wifi_mgmr_task_start() to start the WiFi manager
 *   5. SDK fires CODE_WIFI_ON_MGMR_DONE
 *   6. We call wifi_mgmr_sta_quickconnect() to join the AP
 *   7. SDK fires CODE_WIFI_ON_CONNECTED then CODE_WIFI_ON_GOT_IP
 */
static void wifi_event_handler(async_input_event_t ev, void *priv)
{
    (void)priv;

    switch (ev->code) {
        case CODE_WIFI_ON_INIT_DONE:
            printf("WiFi init done — starting manager\r\n");
            wifi_mgmr_task_start();
            break;

        case CODE_WIFI_ON_MGMR_DONE:
            printf("WiFi manager ready — connecting to '%s'\r\n", wifi_ssid);
            wifi_led_connecting();

            if (wifi_ssid[0] == '\0' || strcmp(wifi_ssid, "YOUR_SSID") == 0) {
                printf("WiFi SSID not set. Edit wifi_ssid in main.c.\r\n");
                wifi_led_disconnected();
                break;
            }

            {
                int ret = wifi_mgmr_sta_quickconnect(wifi_ssid,
                                                     wifi_password[0] != '\0' ? wifi_password : NULL,
                                                     0,
                                                     0);
                printf("WiFi connect request: %d\r\n", ret);
                if (ret != 0) {
                    wifi_led_disconnected();
                }
            }
            break;

        case CODE_WIFI_ON_CONNECTED:
            printf("WiFi associated\r\n");
            break;

        case CODE_WIFI_ON_GOT_IP: {
            uint32_t ip = 0;
            uint32_t mask = 0;
            uint32_t gw = 0;
            ip4_addr_t ip_addr;

            wifi_led_connected();

            if (wifi_sta_ip4_addr_get(&ip, &mask, &gw, NULL) == 0 && ip != 0) {
                ip_addr.addr = ip;
                printf("WiFi got IP: %s\r\n", ip4addr_ntoa(&ip_addr));
            } else {
                printf("WiFi got IP\r\n");
            }

            start_http_server();
        } break;

        case CODE_WIFI_ON_DISCONNECT:
            printf("WiFi disconnected — will retry in 3s\r\n");
            wifi_led_disconnected();
            /* Notify the reconnect task to try again */
            if (wifi_reconnect_handle != NULL) {
                xTaskNotifyGive(wifi_reconnect_handle);
            }
            break;

        default:
            break;
    }
}

/*
 * WiFi auto-reconnect task.
 *
 * Waits for a notification from the disconnect event handler, then
 * retries the connection after a short delay. This handles the common
 * case where the BL616 fails authentication on the first attempt
 * after a cold boot.
 */
static void wifi_reconnect_task(void *param)
{
    (void)param;

    while (1) {
        /* Block until notified by the disconnect handler */
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);

        if (is_hotspot_mode) {
            continue;
        }

        /* Wait 3 seconds before retrying */
        vTaskDelay(pdMS_TO_TICKS(3000));

        if (is_hotspot_mode) {
            continue;
        }

        printf("WiFi reconnecting to '%s'...\r\n", wifi_ssid);
        wifi_led_retrying();

        int ret = wifi_mgmr_sta_quickconnect(wifi_ssid,
                                              wifi_password[0] != '\0' ? wifi_password : NULL,
                                              0,
                                              0);
        if (ret != 0) {
            printf("WiFi reconnect request failed: %d\r\n", ret);
            wifi_led_disconnected();
        }
    }
}

/*
 * WiFi firmware init task.
 *
 * Matches the exact pattern from SDK examples (wifi_http, wifi_tcp, openthread_wifi_br):
 *   1. Register our event filter
 *   2. wifi_task_create()  — spawns the MAC SW task at priority 27
 *   3. fhost_init()        — boots the firmware host
 *   4. Self-delete; the rest is event-driven
 *
 * NOTE: Do NOT call wifi_mgmr_init(), async_event_init(), or tcpip_init()
 * here — those are handled internally by the SDK or must be called earlier.
 */
static void wifi_start_firmware_task(void *param)
{
    (void)param;

    printf("Starting WiFi stack\r\n");

    async_register_event_filter(EV_WIFI, wifi_event_handler, NULL);
    wifi_task_create();
    fhost_init();

    vTaskDelete(NULL);
}

int main(void)
{
    board_init();
    rgb_led_init();
    wifi_led_disconnected();

    if (rfparam_init(0, NULL, 0) != 0) {
        printf("PHY RF init failed\r\n");
        return 0;
    }

    printf("PHY RF init success\r\n");

    /* tcpip_init MUST be called from main(), before the scheduler starts,
     * exactly as every SDK WiFi example does. */
    tcpip_init(NULL, NULL);

    xTaskCreate(wifi_start_firmware_task, "wifi init", 1536, NULL, 10, NULL);
    xTaskCreate(ble_start_task, "ble init", 1536, NULL, 11, NULL);
    xTaskCreate(wifi_reconnect_task, "wifi reconn", 1024, NULL, 10, &wifi_reconnect_handle);
    xTaskCreate(dht11_task, "dht11 task", 1024, NULL, 10, NULL);

    vTaskStartScheduler();

    while (1) {
    }
}
