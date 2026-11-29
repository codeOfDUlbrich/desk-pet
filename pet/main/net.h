// Network: WiFi STA (credentials in NVS, set over the USB console), discovery of the agentpet host
// (a fixed host from NVS if set, else / on failure mDNS _agentpet._tcp) and the WebSocket link at ws://host:port/device.
// Runs in its own task on core 0; the UI only reads net_get_status() and queues commands.
#pragma once
#include <stdbool.h>

#define NET_DEFAULT_PORT 47629

typedef enum {
    NET_NO_WIFI,    // no credentials, or not associated / no IP yet
    NET_NO_HOST,    // WiFi up, no host found or not connected to it
    NET_CONNECTED,  // WebSocket open, hello sent
} net_state_t;

typedef struct {
    net_state_t state;
    char ssid[33];  // configured SSID, empty if none
    char ip[16];    // own IP, empty without WiFi
    char host[64];  // "ip:port" being used or tried, empty if none
    bool host_mdns; // host came from mDNS (else the fixed NVS host)
} net_status_t;

void net_init(void);  // after nvs_flash_init; starts WiFi and the network task
void net_get_status(net_status_t *out);
bool net_connected(void);
const char *net_state_name(net_state_t s);

// Console commands (any task): save to NVS and reconnect. pass may be "" for an open network;
// host NULL or "" clears the fixed host.
void net_set_wifi(const char *ssid, const char *pass);
bool net_set_host(const char *host_port);  // "ip" or "ip:port"; false if malformed
void net_print_status(void);

// Device -> host commands; dropped (false) while not connected. Never block.
bool net_send_select_pet(const char *id);
bool net_send_setting_bool(const char *key, bool value);
bool net_send_setting_int(const char *key, int value);
bool net_send_pet_tap(void);
