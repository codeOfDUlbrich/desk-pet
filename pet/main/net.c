#include "net.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "cJSON.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_websocket_client.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "lwip/inet.h"
#include "mdns.h"
#include "nvs.h"
#include "assets.h"
#include "proto.h"

#define WS_PATH "/device"
#define MDNS_SERVICE "_agentpet"
#define MDNS_PROTO "_tcp"
#define MDNS_TIMEOUT_MS 3000
#define WS_CONNECT_TIMEOUT_MS 10000
#define BACKOFF_MIN_MS 1000
#define BACKOFF_MAX_MS 30000
#define RX_MAX (16 * 1024)  // largest JSON message accepted
#define TX_LEN 192
#define TX_DEPTH 8
#define NVS_NS "net"

#define EV_GOT_IP BIT0
#define EV_WS_UP BIT1
#define EV_WS_DOWN BIT2
#define EV_RECONFIG BIT3  // credentials or host changed: drop the link and start over

static const char *TAG = "net";

static EventGroupHandle_t s_ev;
static SemaphoreHandle_t s_lock;  // guards s_status and s_cfg
static net_status_t s_status;
static struct {
    char ssid[33];
    char pass[65];
    char host[48];  // fixed fallback host (IP), empty if none
    int port;
} s_cfg;
static QueueHandle_t s_txq;  // char[TX_LEN] JSON messages from the UI
static char s_device_id[13];

// Frame reassembly (the client delivers one frame in buffer-sized chunks): text frames into a
// malloc'd buffer, binary asset frames (<= 8 KiB) into a static one.
static char *s_rx;
static asset_rx_t s_bin;
static volatile bool s_reconfiguring;  // net_set_wifi is swapping credentials: no auto-reconnect

const char *net_state_name(net_state_t s)
{
    return s == NET_CONNECTED ? "connected" : s == NET_NO_HOST ? "no-host" : "no-wifi";
}

static void set_host(const char *host, bool mdns)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    strlcpy(s_status.host, host, sizeof(s_status.host));
    s_status.host_mdns = mdns;
    xSemaphoreGive(s_lock);
}

void net_get_status(net_status_t *out)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    *out = s_status;
    xSemaphoreGive(s_lock);
}

bool net_connected(void)
{
    net_status_t st;
    net_get_status(&st);
    return st.state == NET_CONNECTED;
}

// ---- config in NVS ----

static void cfg_load(void)
{
    nvs_handle_t h;
    s_cfg.port = NET_DEFAULT_PORT;
    if (nvs_open(NVS_NS, NVS_READONLY, &h) != ESP_OK) return;
    size_t n = sizeof(s_cfg.ssid);
    nvs_get_str(h, "ssid", s_cfg.ssid, &n);
    n = sizeof(s_cfg.pass);
    nvs_get_str(h, "pass", s_cfg.pass, &n);
    n = sizeof(s_cfg.host);
    nvs_get_str(h, "host", s_cfg.host, &n);
    int32_t port;
    if (nvs_get_i32(h, "port", &port) == ESP_OK) s_cfg.port = port;
    nvs_close(h);
}

static void cfg_save(void)
{
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) != ESP_OK) {
        ESP_LOGE(TAG, "cannot open NVS");
        return;
    }
    nvs_set_str(h, "ssid", s_cfg.ssid);
    nvs_set_str(h, "pass", s_cfg.pass);
    nvs_set_str(h, "host", s_cfg.host);
    nvs_set_i32(h, "port", s_cfg.port);
    nvs_commit(h);
    nvs_close(h);
}

// ---- WiFi ----

// ssid[32] / password[64] are not NUL-terminated when full (32-byte SSID, 64-hex PSK): copy by length.
static esp_err_t wifi_apply_config(void)
{
    wifi_config_t wc = {0};
    xSemaphoreTake(s_lock, portMAX_DELAY);
    memcpy(wc.sta.ssid, s_cfg.ssid, strnlen(s_cfg.ssid, sizeof(wc.sta.ssid)));
    memcpy(wc.sta.password, s_cfg.pass, strnlen(s_cfg.pass, sizeof(wc.sta.password)));
    wc.sta.threshold.authmode = s_cfg.pass[0] ? WIFI_AUTH_WPA2_PSK : WIFI_AUTH_OPEN;
    xSemaphoreGive(s_lock);
    wc.sta.pmf_cfg.capable = true;
    return esp_wifi_set_config(WIFI_IF_STA, &wc);
}

static void on_wifi(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    bool have_ssid = s_status.ssid[0] != 0;
    xSemaphoreGive(s_lock);
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        if (have_ssid) esp_wifi_connect();
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        xEventGroupClearBits(s_ev, EV_GOT_IP);
        xSemaphoreTake(s_lock, portMAX_DELAY);
        s_status.state = NET_NO_WIFI;
        s_status.ip[0] = 0;
        xSemaphoreGive(s_lock);
        // Each attempt scans for a few seconds, so this is no tight loop. While net_set_wifi swaps the
        // credentials it reconnects itself, with the new ones.
        if (have_ssid && !s_reconfiguring) esp_wifi_connect();
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        const ip_event_got_ip_t *e = data;
        char ip[16];
        snprintf(ip, sizeof(ip), IPSTR, IP2STR(&e->ip_info.ip));
        xSemaphoreTake(s_lock, portMAX_DELAY);
        strlcpy(s_status.ip, ip, sizeof(s_status.ip));
        s_status.state = NET_NO_HOST;
        xSemaphoreGive(s_lock);
        ESP_LOGI(TAG, "WiFi up, IP %s", ip);
        xEventGroupSetBits(s_ev, EV_GOT_IP);
    }
}

// ---- WebSocket ----

static void on_ws(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    (void)base;
    const esp_websocket_event_data_t *d = data;
    switch (id) {
    case WEBSOCKET_EVENT_CONNECTED:
        xEventGroupSetBits(s_ev, EV_WS_UP);
        break;
    case WEBSOCKET_EVENT_DISCONNECTED:
    case WEBSOCKET_EVENT_CLOSED:
    case WEBSOCKET_EVENT_ERROR:
        xEventGroupSetBits(s_ev, EV_WS_DOWN);
        break;
    case WEBSOCKET_EVENT_DATA:
        // op 1 = text, 2 = binary (asset chunks), 0 = continuation, >= 8 = control.
        // Chunks of one frame repeat its op_code and FIN. Fragmented messages (FIN 0, or continuation
        // frames) are not part of protocol v1: dropped.
        if (d->op_code != 0x1 && d->op_code != 0x2 && d->op_code != 0x0) break;
        if (d->op_code == 0x0 || !d->fin) {
            if (d->payload_offset == 0) ESP_LOGW(TAG, "fragmented message dropped (op %d)", d->op_code);
            break;
        }
        if (d->op_code == 0x2) {
            if (asset_rx_feed(&s_bin, d->data_ptr, d->data_len, d->payload_offset, d->payload_len))
                assets_on_binary(s_bin.buf, s_bin.len);  // copies it to the storage task
            else if (d->payload_offset == 0 && !s_bin.ok)
                ESP_LOGW(TAG, "binary frame of %d bytes dropped", d->payload_len);
            break;
        }
        if (d->payload_len <= 0 || d->payload_len > RX_MAX) {
            if (d->payload_offset == 0) ESP_LOGW(TAG, "message of %d bytes dropped", d->payload_len);
            break;
        }
        if (d->payload_offset == 0) {
            free(s_rx);
            s_rx = malloc(d->payload_len + 1);
        }
        if (!s_rx || d->payload_offset + d->data_len > d->payload_len) break;
        memcpy(s_rx + d->payload_offset, d->data_ptr, d->data_len);
        if (d->payload_offset + d->data_len == d->payload_len) {
            s_rx[d->payload_len] = 0;
            const char *type = proto_apply(s_rx, d->payload_len);
            ESP_LOGD(TAG, "rx %s (%d bytes)", type, d->payload_len);
            free(s_rx);
            s_rx = NULL;
        }
        break;
    default:
        break;
    }
}

static void send_hello(esp_websocket_client_handle_t ws)
{
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "type", "hello");
    cJSON_AddNumberToObject(o, "proto", 1);
    cJSON_AddStringToObject(o, "deviceId", s_device_id);
    cJSON *caps = cJSON_AddObjectToObject(o, "caps");
    cJSON_AddNumberToObject(caps, "w", 360);
    cJSON_AddNumberToObject(caps, "h", 360);
    cJSON_AddStringToObject(caps, "fmt", "rgb565be");
    cJSON_AddStringToObject(caps, "shape", "round");
    char *s = cJSON_PrintUnformatted(o);
    if (s) esp_websocket_client_send_text(ws, s, strlen(s), pdMS_TO_TICKS(2000));
    cJSON_free(s);
    cJSON_Delete(o);
}

// The fixed host from NVS when one is set and prefer_fixed; otherwise mDNS, then the fixed host.
// Writes "ip" and port and whether it came from mDNS; false if there is nothing to try.
static bool discover(bool prefer_fixed, char *ip, size_t n, int *port, bool *via_mdns)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    char fixed[sizeof(s_cfg.host)];
    strlcpy(fixed, s_cfg.host, sizeof(fixed));
    int fixed_port = s_cfg.port;
    xSemaphoreGive(s_lock);
    if (prefer_fixed && fixed[0]) {
        strlcpy(ip, fixed, n);
        *port = fixed_port;
        *via_mdns = false;
        return true;
    }
    mdns_result_t *res = NULL;
    bool found = false;
    if (mdns_query_ptr(MDNS_SERVICE, MDNS_PROTO, MDNS_TIMEOUT_MS, 4, &res) == ESP_OK) {
        for (mdns_result_t *r = res; r && !found; r = r->next) {
            esp_ip4_addr_t a = {0};
            for (mdns_ip_addr_t *x = r->addr; x; x = x->next) {
                if (x->addr.type == ESP_IPADDR_TYPE_V4) {
                    a = x->addr.u_addr.ip4;
                    break;
                }
            }
            if (!a.addr && r->hostname) mdns_query_a(r->hostname, 2000, &a);
            if (a.addr && r->port) {
                snprintf(ip, n, IPSTR, IP2STR(&a));
                *port = r->port;
                found = true;
            }
        }
        mdns_query_results_free(res);
    }
    *via_mdns = found;
    if (!found && fixed[0]) {
        strlcpy(ip, fixed, n);
        *port = fixed_port;
        found = true;
    }
    return found;
}

static bool ws_send_text(const char *json, void *ctx)
{
    return esp_websocket_client_send_text(ctx, json, strlen(json), pdMS_TO_TICKS(1000)) >= 0;
}

// Sleep for the backoff (cut short by a config change), then double it.
static void backoff_wait(int *ms)
{
    xEventGroupWaitBits(s_ev, EV_RECONFIG, pdFALSE, pdFALSE, pdMS_TO_TICKS(*ms));
    *ms = *ms * 2 > BACKOFF_MAX_MS ? BACKOFF_MAX_MS : *ms * 2;
}

static void net_task(void *arg)
{
    (void)arg;
    int backoff = BACKOFF_MIN_MS;
    bool prefer_fixed = true;  // a set fixed host is tried first; after it fails once, mDNS gets a turn
    char ip[48], uri[96], msg[TX_LEN];
    for (;;) {
        if (xEventGroupClearBits(s_ev, EV_RECONFIG) & EV_RECONFIG) {  // new WiFi or host: start fresh
            backoff = BACKOFF_MIN_MS;
            prefer_fixed = true;
        }
        if (!(xEventGroupGetBits(s_ev) & EV_GOT_IP)) {
            xEventGroupWaitBits(s_ev, EV_GOT_IP, pdFALSE, pdTRUE, portMAX_DELAY);
            backoff = BACKOFF_MIN_MS;  // (re)joined WiFi
        }
        int port = NET_DEFAULT_PORT;
        bool mdns = false;
        if (!discover(prefer_fixed, ip, sizeof(ip), &port, &mdns)) {
            set_host("", false);
            ESP_LOGW(TAG, "no %s.%s host found and no fixed host; retry in %d ms", MDNS_SERVICE, MDNS_PROTO, backoff);
            backoff_wait(&backoff);
            continue;
        }
        char host[64];
        snprintf(host, sizeof(host), "%s:%d", ip, port);
        set_host(host, mdns);
        snprintf(uri, sizeof(uri), "ws://%s%s", host, WS_PATH);
        ESP_LOGI(TAG, "connecting %s (%s)", uri, mdns ? "mDNS" : "fixed host");

        const esp_websocket_client_config_t wc = {
            .uri = uri,
            .disable_auto_reconnect = true,  // backoff and rediscovery happen here
            .buffer_size = 4096,
            .task_stack = 6144,
            .task_core_id_set = true,
            .task_core_id = 0,  // keep core 1 for the UI
            .network_timeout_ms = 5000,
            .ping_interval_sec = 10,
            .pingpong_timeout_sec = 25,
        };
        esp_websocket_client_handle_t ws = esp_websocket_client_init(&wc);
        if (!ws) {
            backoff_wait(&backoff);
            continue;
        }
        esp_websocket_register_events(ws, WEBSOCKET_EVENT_ANY, on_ws, NULL);
        xEventGroupClearBits(s_ev, EV_WS_UP | EV_WS_DOWN);
        esp_websocket_client_start(ws);
        EventBits_t b = xEventGroupWaitBits(s_ev, EV_WS_UP | EV_WS_DOWN | EV_RECONFIG, pdFALSE, pdFALSE,
                                            pdMS_TO_TICKS(WS_CONNECT_TIMEOUT_MS));
        bool up = (b & EV_WS_UP) && !(b & (EV_WS_DOWN | EV_RECONFIG));
        if (up) {
            ESP_LOGI(TAG, "connected");
            backoff = BACKOFF_MIN_MS;
            prefer_fixed = true;  // after this link drops, the fixed host (if set) goes first again
            xQueueReset(s_txq);  // nothing queued while offline goes out late
            send_hello(ws);
            xSemaphoreTake(s_lock, portMAX_DELAY);  // on_wifi sets NO_WIFI under this lock
            if (xEventGroupGetBits(s_ev) & EV_GOT_IP) s_status.state = NET_CONNECTED;
            xSemaphoreGive(s_lock);
            for (;;) {
                b = xEventGroupGetBits(s_ev);
                if ((b & (EV_WS_DOWN | EV_RECONFIG)) || !(b & EV_GOT_IP)) break;
                if (xQueueReceive(s_txq, msg, pdMS_TO_TICKS(100)) == pdTRUE)
                    esp_websocket_client_send_text(ws, msg, strlen(msg), pdMS_TO_TICKS(1000));
                assets_poll(ws_send_text, ws);  // request_asset for missing sprites
            }
            ESP_LOGW(TAG, "disconnected");
        } else {
            ESP_LOGW(TAG, "connect to %s failed; retry in %d ms", host, backoff);
            prefer_fixed = mdns;  // alternate between the fixed host and mDNS while failing
        }
        esp_websocket_client_destroy(ws);
        free(s_rx);
        s_rx = NULL;
        s_bin.ok = false;
        assets_on_disconnect();  // partial transfers are dropped; asked for again after reconnecting
        xSemaphoreTake(s_lock, portMAX_DELAY);
        if (s_status.state == NET_CONNECTED) s_status.state = NET_NO_HOST;
        xSemaphoreGive(s_lock);
        if (!(xEventGroupGetBits(s_ev) & EV_RECONFIG)) backoff_wait(&backoff);
    }
}

// ---- public ----

void net_init(void)
{
    s_lock = xSemaphoreCreateMutex();
    s_ev = xEventGroupCreate();
    s_txq = xQueueCreate(TX_DEPTH, TX_LEN);
    cfg_load();
    strlcpy(s_status.ssid, s_cfg.ssid, sizeof(s_status.ssid));
    s_status.state = NET_NO_WIFI;

    uint8_t mac[6];
    esp_read_mac(mac, ESP_MAC_WIFI_STA);
    snprintf(s_device_id, sizeof(s_device_id), "%02x%02x%02x%02x%02x%02x", mac[0], mac[1], mac[2], mac[3], mac[4],
             mac[5]);

    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    esp_netif_create_default_wifi_sta();
    wifi_init_config_t ic = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&ic));
    ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM));  // credentials live in our own NVS keys
    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_wifi, NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_wifi, NULL));
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(wifi_apply_config());
    ESP_ERROR_CHECK(esp_wifi_start());
    // No modem sleep: with it the AP holds our packets until the next DTIM beacon, which throttled
    // asset transfers to about one TCP segment per beacon (~0.35-1.5 KB/s). The knob runs on USB power.
    ESP_ERROR_CHECK(esp_wifi_set_ps(WIFI_PS_NONE));
    ESP_ERROR_CHECK(mdns_init());
    mdns_hostname_set("desk-pet");

    xTaskCreatePinnedToCore(net_task, "net", 6144, NULL, 4, NULL, 0);
    printf("NET device %s, %s\n", s_device_id,
           s_cfg.ssid[0] ? "connecting to saved WiFi" : "no WiFi saved: wifi <ssid> <pass> on this console");
}

void net_set_wifi(const char *ssid, const char *pass)
{
    size_t pl = strlen(pass);
    if (strlen(ssid) > sizeof(s_cfg.ssid) - 1 || pl > sizeof(s_cfg.pass) - 1 || (pl > 0 && pl < 8)) {
        printf("wifi not saved: SSID max 32 bytes, password 8-64 characters (or none)\n");
        return;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    strlcpy(s_cfg.ssid, ssid, sizeof(s_cfg.ssid));
    strlcpy(s_cfg.pass, pass, sizeof(s_cfg.pass));
    strlcpy(s_status.ssid, ssid, sizeof(s_status.ssid));
    cfg_save();
    xSemaphoreGive(s_lock);
    printf("wifi saved: ssid=\"%s\"%s\n", ssid, pass[0] ? "" : " (open network)");

    // Stop the current (or pending) association first: the driver refuses a new config while
    // connecting, and on_wifi must not reconnect with the old one in between.
    s_reconfiguring = true;
    esp_wifi_disconnect();
    esp_err_t err = ESP_FAIL;
    for (int i = 0; i < 10 && err != ESP_OK; i++) {
        err = wifi_apply_config();
        if (err != ESP_OK) vTaskDelay(pdMS_TO_TICKS(100));
    }
    if (err != ESP_OK) ESP_LOGE(TAG, "esp_wifi_set_config: %s", esp_err_to_name(err));
    xEventGroupSetBits(s_ev, EV_RECONFIG);
    esp_wifi_connect();
    s_reconfiguring = false;
}

bool net_set_host(const char *host_port)
{
    char ip[48] = "";
    int port = NET_DEFAULT_PORT;
    if (host_port && host_port[0]) {
        strlcpy(ip, host_port, sizeof(ip));
        char *colon = strchr(ip, ':');
        if (colon) {
            *colon = 0;
            port = atoi(colon + 1);
        }
        struct in_addr tmp;
        if (!inet_aton(ip, &tmp) || port <= 0 || port > 65535) return false;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    strlcpy(s_cfg.host, ip, sizeof(s_cfg.host));
    s_cfg.port = port;
    cfg_save();
    xSemaphoreGive(s_lock);
    xEventGroupSetBits(s_ev, EV_RECONFIG);
    if (ip[0]) printf("host saved: %s:%d (tried before mDNS)\n", ip, port);
    else printf("host cleared: mDNS only\n");
    return true;
}

void net_print_status(void)
{
    net_status_t st;
    net_get_status(&st);
    xSemaphoreTake(s_lock, portMAX_DELAY);
    char fixed[64] = "-";
    if (s_cfg.host[0]) snprintf(fixed, sizeof(fixed), "%s:%d", s_cfg.host, s_cfg.port);
    xSemaphoreGive(s_lock);
    printf("net: %s  device=%s  ssid=\"%s\"  ip=%s  host=%s%s  fixed-host=%s\n", net_state_name(st.state), s_device_id,
           st.ssid, st.ip[0] ? st.ip : "-", st.host[0] ? st.host : "-",
           st.host[0] ? (st.host_mdns ? " (mDNS)" : " (fixed)") : "", fixed);
}

static bool send_json(cJSON *o)
{
    bool ok = false;
    if (net_connected()) {
        char msg[TX_LEN];
        if (cJSON_PrintPreallocated(o, msg, sizeof(msg), false)) ok = xQueueSend(s_txq, msg, 0) == pdTRUE;
    }
    cJSON_Delete(o);
    return ok;
}

static cJSON *cmd(const char *type)
{
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "type", type);
    return o;
}

bool net_send_select_pet(const char *id)
{
    cJSON *o = cmd("select_pet");
    cJSON_AddStringToObject(o, "id", id);
    return send_json(o);
}

bool net_send_setting_bool(const char *key, bool value)
{
    cJSON *o = cmd("set_setting");
    cJSON_AddStringToObject(o, "key", key);
    cJSON_AddBoolToObject(o, "value", value);
    return send_json(o);
}

bool net_send_setting_int(const char *key, int value)
{
    cJSON *o = cmd("set_setting");
    cJSON_AddStringToObject(o, "key", key);
    cJSON_AddNumberToObject(o, "value", value);
    return send_json(o);
}

bool net_send_pet_tap(void)
{
    return send_json(cmd("pet_tap"));
}
