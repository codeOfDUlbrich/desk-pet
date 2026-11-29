#include "console.h"

#include <stdio.h>
#include <string.h>
#include "driver/usb_serial_jtag.h"
#include "driver/usb_serial_jtag_vfs.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "net.h"

#define LINE_MAX_LEN 160
#define MAX_ARGS 4
#define STACK 6144

static const char *TAG = "console";

// Split in place on spaces; "double quotes" group words, backslash escapes the next char.
static int split(char *s, char **argv)
{
    int argc = 0;
    char *w = s;
    while (*s && argc < MAX_ARGS) {
        while (*s == ' ' || *s == '\t') s++;
        if (!*s) break;
        argv[argc++] = w;
        bool quoted = false;
        for (; *s; s++) {
            if (*s == '\\' && s[1]) {
                *w++ = *++s;
            } else if (*s == '"') {
                quoted = !quoted;
            } else if (!quoted && (*s == ' ' || *s == '\t')) {
                s++;
                break;
            } else {
                *w++ = *s;
            }
        }
        *w++ = 0;
    }
    return argc;
}

static void run(char *line)
{
    char *argv[MAX_ARGS];
    int argc = split(line, argv);
    if (argc == 0) return;
    if (!strcmp(argv[0], "wifi") && (argc == 2 || argc == 3) && argv[1][0]) {
        net_set_wifi(argv[1], argc == 3 ? argv[2] : "");
        ESP_LOGI(TAG, "stack headroom %u bytes", (unsigned)uxTaskGetStackHighWaterMark(NULL));
    } else if (!strcmp(argv[0], "host") && argc == 2) {
        if (!net_set_host(strcmp(argv[1], "clear") ? argv[1] : "")) printf("bad host: use host <ip>[:port] or host clear\n");
    } else if (!strcmp(argv[0], "net") && argc == 1) {
        net_print_status();
    } else {
        printf("commands: wifi <ssid> [pass] | host <ip>[:port] | host clear | net  (quote names with spaces)\n");
    }
}

// Reads the USB-Serial-JTAG driver's RX ring buffer directly (blocking with a timeout).
static void console_task(void *arg)
{
    (void)arg;
    char line[LINE_MAX_LEN], buf[64];
    int len = 0;
    bool overflow = false;
    for (;;) {
        int n = usb_serial_jtag_read_bytes(buf, sizeof(buf), pdMS_TO_TICKS(200));
        if (n <= 0) continue;
        for (int i = 0; i < n; i++) {
            char c = buf[i];
            if (c == '\r' || c == '\n') {
                line[len] = 0;
                if (overflow) printf("line too long\n");
                else run(line);
                len = 0;
                overflow = false;
            } else if (len < LINE_MAX_LEN - 1) {
                if ((unsigned char)c >= 0x20 && c != 0x7f) line[len++] = c;  // keeps UTF-8 bytes (SSID "Büro")
            } else {
                overflow = true;
            }
        }
    }
}

// Without the driver, console input is unreadable: the VFS's no-driver read() counts available bytes
// through the driver's ring buffer and so always sees 0. With it, stdout goes through the driver too;
// its VFS write gives up at once while no USB host is connected and drops output (after one short
// wait) when the host stops reading, so printf / logging never block the UI.
void console_start(void)
{
    usb_serial_jtag_driver_config_t cfg = USB_SERIAL_JTAG_DRIVER_CONFIG_DEFAULT();
    cfg.tx_buffer_size = 1024;
    cfg.rx_buffer_size = 512;
    fflush(stdout);
    ESP_ERROR_CHECK(usb_serial_jtag_driver_install(&cfg));
    usb_serial_jtag_vfs_use_driver();
    xTaskCreatePinnedToCore(console_task, "console", STACK, NULL, 2, NULL, 0);
}
