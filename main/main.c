/*
 * ESP32-S3 USB DAC (UAC speaker -> I2S -> PCM5102)
 * Reuses the internet-radio pin layout. UNTESTED starter code.
 *
 * Setup:
 *   idf.py add-dependency "espressif/usb_device_uac"
 *   idf.py menuconfig  -> set UAC sample rate (48000), speaker channels = 2
 *   idf.py build flash   (flash via the UART port, run with the native USB port)
 *
 * Put this file in main/main.c (CMakeLists: idf_component_register(SRCS "main.c" INCLUDE_DIRS "."))
 */
#include <stdint.h>
#include <stdbool.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "driver/i2s_std.h"
#include "esp_log.h"
#include "usb_device_uac.h"

/* ---------- Pins (same as the radio) ---------- */
#define I2S_DOUT   7
#define I2S_BCLK   5
#define I2S_LRC    6
#define BTN_LEFT   10   /* volume down */
#define BTN_CENTER 11   /* mute toggle */
#define BTN_RIGHT  12   /* volume up   */

#ifndef CONFIG_UAC_SAMPLE_RATE
#define CONFIG_UAC_SAMPLE_RATE 48000
#endif
#define SAMPLE_RATE CONFIG_UAC_SAMPLE_RATE

static const char *TAG = "usb_dac";
static i2s_chan_handle_t s_tx;

static volatile uint32_t s_host_vol = 50;   /* 0..100 from PC volume slider */
static volatile bool     s_host_mute = false;
static volatile int      s_local_vol = 100; /* 0..100 from buttons */
static volatile bool     s_local_mute = false;

/* ---------- USB callbacks ---------- */
static esp_err_t uac_out_cb(uint8_t *buf, size_t len, void *arg)
{
    int16_t *s = (int16_t *)buf;
    size_t n = len / sizeof(int16_t);

    uint32_t g = (s_host_vol * (uint32_t)s_local_vol) / 100;   /* 0..100 */
    if (s_host_mute || s_local_mute) g = 0;
    uint32_t g2 = (g * g) / 100;                               /* squared curve, 0..100 */

    for (size_t i = 0; i < n; i++) {
        s[i] = (int16_t)(((int32_t)s[i] * (int32_t)g2) / 100);
    }

    size_t written = 0;
    i2s_channel_write(s_tx, buf, len, &written, 1000);
    return ESP_OK;
}

static void uac_mute_cb(uint32_t mute, void *arg)   { s_host_mute = mute; }
static void uac_volume_cb(uint32_t vol, void *arg)  { s_host_vol = vol > 100 ? 100 : vol; }

/* ---------- I2S ---------- */
static void i2s_init(void)
{
    i2s_chan_config_t chan_cfg = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
    chan_cfg.dma_desc_num = 8;
    chan_cfg.dma_frame_num = 240;
    ESP_ERROR_CHECK(i2s_new_channel(&chan_cfg, &s_tx, NULL));

    i2s_std_config_t std_cfg = {
        .clk_cfg  = I2S_STD_CLK_DEFAULT_CONFIG(SAMPLE_RATE),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO),
        .gpio_cfg = {
            .mclk = I2S_GPIO_UNUSED,   /* PCM5102 makes its own clock (SCK tied to GND) */
            .bclk = I2S_BCLK,
            .ws   = I2S_LRC,
            .dout = I2S_DOUT,
            .din  = I2S_GPIO_UNUSED,
        },
    };
    ESP_ERROR_CHECK(i2s_channel_init_std_mode(s_tx, &std_cfg));
    ESP_ERROR_CHECK(i2s_channel_enable(s_tx));
}

/* ---------- Buttons ---------- */
static void buttons_task(void *arg)
{
    const gpio_num_t pins[3] = { BTN_LEFT, BTN_CENTER, BTN_RIGHT };
    for (int i = 0; i < 3; i++) {
        gpio_config_t c = {
            .pin_bit_mask = 1ULL << pins[i],
            .mode = GPIO_MODE_INPUT,
            .pull_up_en = GPIO_PULLUP_ENABLE,
        };
        gpio_config(&c);
    }
    bool center_prev = false;
    while (1) {
        if (!gpio_get_level(BTN_LEFT) && s_local_vol > 0)    s_local_vol -= 2;
        if (!gpio_get_level(BTN_RIGHT) && s_local_vol < 100) s_local_vol += 2;
        bool center = !gpio_get_level(BTN_CENTER);
        if (center && !center_prev) s_local_mute = !s_local_mute;
        center_prev = center;
        vTaskDelay(pdMS_TO_TICKS(60));
    }
}

void app_main(void)
{
    i2s_init();

    uac_device_config_t cfg = {
        .skip_tinyusb_init = false,
        .output_cb = uac_out_cb,
        .set_mute_cb = uac_mute_cb,
        .set_volume_cb = uac_volume_cb,
        .cb_ctx = NULL,
    };
    ESP_ERROR_CHECK(uac_device_init(&cfg));

    xTaskCreate(buttons_task, "buttons", 2048, NULL, 5, NULL);
    ESP_LOGI(TAG, "USB DAC running at %d Hz", SAMPLE_RATE);
}
