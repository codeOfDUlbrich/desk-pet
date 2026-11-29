#include "knob_hw.h"

#include <math.h>
#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "esp_log.h"
#include "driver/spi_master.h"
#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_sh8601.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "lcd_init_cmds.h"

#define LCD_HOST SPI2_HOST
#define PIN_SCLK 13
#define PIN_CS 14
#define PIN_D0 15
#define PIN_D1 16
#define PIN_D2 17
#define PIN_D3 18
#define PIN_RST 21
#define PIN_BL 47
#define PIN_ENC_A 8
#define PIN_ENC_B 7
#define PIN_TP_INT 9
#define PIN_TP_RST 10
#define PIN_I2C_SDA 11
#define PIN_I2C_SCL 12
#define DRV2605_ADDR 0x5A
#define CST816_ADDR 0x15
#define STRIP 72  // rows per DMA strip: measured sweet spot (bench/results-20261128-221328.log)

static const char *TAG = "knob_hw";
static i2c_master_bus_handle_t s_i2c;
static i2c_master_dev_handle_t s_drv;
static i2c_master_dev_handle_t s_tp;  // CST816 touch controller, NULL if it never answered
static bool s_tp_down;
static QueueHandle_t s_haptic_q;

static esp_lcd_panel_io_handle_t s_io;
static esp_lcd_panel_handle_t s_panel;
static SemaphoreHandle_t s_free_bufs;  // strip buffers not on the wire
static uint16_t *s_buf[2];
static int s_cur;
static volatile int s_enc;
static volatile int s_taps;
static volatile int64_t s_last_touch_us;

static bool IRAM_ATTR on_color_done(esp_lcd_panel_io_handle_t io, esp_lcd_panel_io_event_data_t *e, void *ctx)
{
    BaseType_t woken = pdFALSE;
    xSemaphoreGiveFromISR(s_free_bufs, &woken);
    return woken == pdTRUE;
}

static void lcd_up(int hz)
{
    const spi_bus_config_t bus = SH8601_PANEL_BUS_QSPI_CONFIG(PIN_SCLK, PIN_D0, PIN_D1, PIN_D2, PIN_D3,
                                                              KNOB_W * STRIP * sizeof(uint16_t));
    ESP_ERROR_CHECK(spi_bus_initialize(LCD_HOST, &bus, SPI_DMA_CH_AUTO));
    esp_lcd_panel_io_spi_config_t ioc = SH8601_PANEL_IO_QSPI_CONFIG(PIN_CS, on_color_done, NULL);
    ioc.pclk_hz = hz;
    ESP_ERROR_CHECK(esp_lcd_new_panel_io_spi((esp_lcd_spi_bus_handle_t)LCD_HOST, &ioc, &s_io));
    sh8601_vendor_config_t vc = {
        .init_cmds = lcd_init_cmds,
        .init_cmds_size = lcd_init_cmds_size,
        .flags = {.use_qspi_interface = 1},
    };
    const esp_lcd_panel_dev_config_t pc = {
        .reset_gpio_num = PIN_RST,
        .rgb_ele_order = LCD_RGB_ELEMENT_ORDER_RGB,
        .bits_per_pixel = 16,
        .vendor_config = &vc,
    };
    ESP_ERROR_CHECK(esp_lcd_new_panel_sh8601(s_io, &pc, &s_panel));
    ESP_ERROR_CHECK(esp_lcd_panel_reset(s_panel));
    ESP_ERROR_CHECK(esp_lcd_panel_init(s_panel));
    ESP_ERROR_CHECK(esp_lcd_panel_disp_on_off(s_panel, true));
}

// Visible chord of the round panel for rows [y0, y0+rows): x start and width, both even.
static void chord(int y0, int rows, int *x0, int *w)
{
    const int r = KNOB_W / 2;
    int d = 0;
    if (y0 + rows <= r) d = r - (y0 + rows);
    else if (y0 >= r) d = y0 - r;
    int half = (int)ceilf(sqrtf((float)(r * r - d * d)));
    int x = (r - half) & ~1;
    int x_end = r + half;
    if (x_end & 1) x_end++;
    if (x_end > KNOB_W) x_end = KNOB_W;
    *x0 = x;
    *w = x_end - x;
}

void knob_push_frame(knob_gen_fn gen, void *ctx)
{
    for (int y0 = 0; y0 < KNOB_H; y0 += STRIP) {
        int rows = STRIP < KNOB_H - y0 ? STRIP : KNOB_H - y0;
        int x0, w;
        chord(y0, rows, &x0, &w);
        xSemaphoreTake(s_free_bufs, portMAX_DELAY);  // the strip rendered two steps ago is sent
        uint16_t *b = s_buf[s_cur];
        s_cur ^= 1;
        gen(b, y0, rows, x0, w, ctx);
        esp_lcd_panel_draw_bitmap(s_panel, x0, y0, x0 + w, y0 + rows, b);
    }
}

void knob_wait_idle(void)
{
    xSemaphoreTake(s_free_bufs, portMAX_DELAY);
    xSemaphoreTake(s_free_bufs, portMAX_DELAY);
    xSemaphoreGive(s_free_bufs);
    xSemaphoreGive(s_free_bufs);
}

// Knob = bidirectional switch (not quadrature): a click right pulses A low, a click left pulses B
// low. Sampled every 1 ms; a step counts when a line has read low twice in a row.
static void enc_tick(void *arg)
{
    static const int pins[2] = {PIN_ENC_A, PIN_ENC_B};
    static int level[2] = {1, 1}, debounce[2];
    for (int i = 0; i < 2; i++) {
        int l = gpio_get_level(pins[i]);
        if (l == level[i]) {
            debounce[i] = 0;
        } else if (++debounce[i] >= 2) {
            level[i] = l;
            debounce[i] = 0;
            if (l == 0) s_enc += i == 0 ? 1 : -1;
        }
    }
}

// The CST816 pulses its INT line while a finger is down: a new burst after 300 ms quiet = one tap.
static void IRAM_ATTR touch_isr(void *arg)
{
    int64_t now = esp_timer_get_time();
    if (now - s_last_touch_us > 300000) s_taps++;
    s_last_touch_us = now;
}

static esp_err_t tp_write(uint8_t reg, uint8_t val)
{
    uint8_t b[2] = {reg, val};
    return i2c_master_transmit(s_tp, b, 2, 50);
}

// Reset pulse, then (I2C bus already up) disable the CST816's auto-sleep so it keeps answering on
// I2C; asleep it only wakes on a touch. The INT line keeps counting taps as before.
static void touch_up(void)
{
    gpio_config_t rst = {.pin_bit_mask = 1ULL << PIN_TP_RST, .mode = GPIO_MODE_OUTPUT};
    ESP_ERROR_CHECK(gpio_config(&rst));
    gpio_set_level(PIN_TP_RST, 0);
    vTaskDelay(pdMS_TO_TICKS(20));
    gpio_set_level(PIN_TP_RST, 1);
    vTaskDelay(pdMS_TO_TICKS(100));
    gpio_config_t in = {
        .pin_bit_mask = 1ULL << PIN_TP_INT,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .intr_type = GPIO_INTR_NEGEDGE,
    };
    ESP_ERROR_CHECK(gpio_config(&in));
    ESP_ERROR_CHECK(gpio_install_isr_service(0));
    ESP_ERROR_CHECK(gpio_isr_handler_add(PIN_TP_INT, touch_isr, NULL));

    i2c_device_config_t dc = {.dev_addr_length = I2C_ADDR_BIT_LEN_7, .device_address = CST816_ADDR, .scl_speed_hz = 300000};
    ESP_ERROR_CHECK(i2c_master_bus_add_device(s_i2c, &dc, &s_tp));
    uint8_t reg = 0xA7, id[3] = {0};  // ChipID, ProjID, FwVersion
    if (i2c_master_transmit_receive(s_tp, &reg, 1, id, 3, 50) != ESP_OK) {
        ESP_LOGW(TAG, "CST816 not answering at 0x%02X: touch coordinates off, INT taps only", CST816_ADDR);
        i2c_master_bus_rm_device(s_tp);
        s_tp = NULL;
        return;
    }
    if (tp_write(0xFE, 0x01) != ESP_OK) ESP_LOGW(TAG, "CST816: could not disable auto-sleep");  // DisAutoSleep
    ESP_LOGI(TAG, "CST816 ready (chip 0x%02X, project 0x%02X, fw 0x%02X)", id[0], id[1], id[2]);
}

bool knob_touch_read(knob_touch_t *t)
{
    if (!s_tp) {
        t->down = false;
        return false;
    }
    // While no finger is down, only ask the chip after its INT line fired (it pulses while touched),
    // so a chip that fell asleep anyway is never addressed. While down, poll every call.
    if (!s_tp_down && esp_timer_get_time() - s_last_touch_us > 50000) {
        t->down = false;
        return true;
    }
    uint8_t reg = 0x01, b[6];  // gesture, finger count, X high/low, Y high/low
    if (i2c_master_transmit_receive(s_tp, &reg, 1, b, sizeof(b), 20) != ESP_OK) {
        s_tp_down = t->down = false;
        return true;
    }
    int event = b[2] >> 6;  // 0 press, 1 lift, 2 contact
    t->gesture = b[0];
    t->down = s_tp_down = b[1] > 0 && event != 1;
    int x = ((b[2] & 0x0F) << 8) | b[3], y = ((b[4] & 0x0F) << 8) | b[5];
#if KNOB_TOUCH_SWAP_XY
    int tmp = x;
    x = y;
    y = tmp;
#endif
#if KNOB_TOUCH_MIRROR_X
    x = KNOB_W - 1 - x;
#endif
#if KNOB_TOUCH_MIRROR_Y
    y = KNOB_H - 1 - y;
#endif
    t->x = x < 0 ? 0 : x >= KNOB_W ? KNOB_W - 1 : x;
    t->y = y < 0 ? 0 : y >= KNOB_H ? KNOB_H - 1 : y;
    return true;
}

static void encoder_up(void)
{
    gpio_config_t io = {
        .pin_bit_mask = (1ULL << PIN_ENC_A) | (1ULL << PIN_ENC_B),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
    };
    ESP_ERROR_CHECK(gpio_config(&io));
    const esp_timer_create_args_t args = {.callback = enc_tick, .name = "enc"};
    esp_timer_handle_t t;
    ESP_ERROR_CHECK(esp_timer_create(&args, &t));
    ESP_ERROR_CHECK(esp_timer_start_periodic(t, 1000));
}

static esp_err_t drv_write(uint8_t reg, uint8_t val)
{
    uint8_t b[2] = {reg, val};
    return i2c_master_transmit(s_drv, b, 2, 50);
}

static esp_err_t drv_read(uint8_t reg, uint8_t *val)
{
    return i2c_master_transmit_receive(s_drv, &reg, 1, val, 1, 50);
}

static void haptic_task(void *arg)
{
    uint8_t effect;
    for (;;) {
        if (xQueueReceive(s_haptic_q, &effect, portMAX_DELAY) != pdTRUE) continue;
        drv_write(0x04, effect);  // waveform sequence slot 1
        drv_write(0x05, 0);       // end of sequence
        drv_write(0x0C, 1);       // GO
    }
}

// One I2C bus for the DRV2605 (haptics) and the CST816 (touch); the driver serialises access.
static void i2c_up(void)
{
    i2c_master_bus_config_t bc = {
        .i2c_port = -1,
        .sda_io_num = PIN_I2C_SDA,
        .scl_io_num = PIN_I2C_SCL,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };
    ESP_ERROR_CHECK(i2c_new_master_bus(&bc, &s_i2c));
}

// DRV2605 set up like Waveshare's demo: ERM library 5, internal trigger (GO bit over I2C).
static void haptic_up(void)
{
    i2c_device_config_t dc = {.dev_addr_length = I2C_ADDR_BIT_LEN_7, .device_address = DRV2605_ADDR, .scl_speed_hz = 300000};
    ESP_ERROR_CHECK(i2c_master_bus_add_device(s_i2c, &dc, &s_drv));
    uint8_t status = 0, fb = 0, c3 = 0;
    if (drv_read(0x00, &status) != ESP_OK) {
        ESP_LOGW(TAG, "DRV2605 not answering at 0x%02X: haptics off", DRV2605_ADDR);
        s_drv = NULL;
        return;
    }
    drv_write(0x01, 0x00);  // MODE: out of standby, internal trigger
    drv_write(0x02, 0x00);  // no real-time playback
    drv_write(0x0D, 0x00);  // no overdrive
    drv_write(0x0E, 0x00);
    drv_write(0x0F, 0x00);
    drv_write(0x10, 0x00);
    drv_write(0x13, 0x64);
    drv_write(0x03, 5);  // effect library 5 (ERM)
    drv_read(0x1A, &fb);
    drv_write(0x1A, fb & 0x7F);  // ERM, not LRA
    drv_read(0x1D, &c3);
    drv_write(0x1D, c3 | 0x20);  // ERM open loop
    ESP_LOGI(TAG, "DRV2605 ready (status 0x%02X)", status);
    s_haptic_q = xQueueCreate(4, sizeof(uint8_t));
    xTaskCreate(haptic_task, "haptic", 3072, NULL, 3, NULL);
}

void knob_haptic(uint8_t effect)
{
    if (s_haptic_q) xQueueSend(s_haptic_q, &effect, 0);
}

void knob_hw_init(int lcd_mhz)
{
    gpio_config_t bl = {.pin_bit_mask = 1ULL << PIN_BL, .mode = GPIO_MODE_OUTPUT};
    ESP_ERROR_CHECK(gpio_config(&bl));
    gpio_set_level(PIN_BL, 1);  // AO3400 low-side switch: high = backlight on

    s_free_bufs = xSemaphoreCreateCounting(2, 2);
    for (int i = 0; i < 2; i++) {
        s_buf[i] = heap_caps_malloc(KNOB_W * STRIP * sizeof(uint16_t), MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
        assert(s_buf[i]);
    }
    lcd_up(lcd_mhz * 1000 * 1000);
    encoder_up();
    i2c_up();
    touch_up();
    haptic_up();
}

int knob_enc_count(void)
{
    return s_enc;
}

int knob_taps(void)
{
    return s_taps;
}
