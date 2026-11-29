// Line commands on the USB-Serial-JTAG console (provisioning without files or sdkconfig):
//   wifi <ssid> [pass]     save WiFi credentials to NVS and reconnect
//   host <ip>[:port]       fixed agentpet host, tried before mDNS ("host clear" removes it)
//   net                    print the network status
#pragma once

void console_start(void);
