#include "oled_status.h"

#include <stdio.h>
#include <string.h>
#include "driver/i2c_master.h"
#include "esp_log.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "config_store.h"
#include "font8x8_basic.h"
#include "status.h"

static const char *TAG = "oled";

/* Qwiic on Shrike-Fi: GPIO6 SCL, GPIO7 SDA. Optional SSD1306 128x64. */
#define OLED_SCL GPIO_NUM_6
#define OLED_SDA GPIO_NUM_7
#define OLED_W 128
#define OLED_H 64

static i2c_master_dev_handle_t s_dev;
static uint8_t s_fb[OLED_W * OLED_H / 8];

static esp_err_t oled_cmd(uint8_t cmd)
{
    uint8_t buf[2] = {0x00, cmd};
    return i2c_master_transmit(s_dev, buf, sizeof(buf), 50);
}

static void fb_clear(void)
{
    memset(s_fb, 0, sizeof(s_fb));
}

static void fb_pixel(int x, int y)
{
    if (x < 0 || y < 0 || x >= OLED_W || y >= OLED_H) {
        return;
    }
    s_fb[x + (y / 8) * OLED_W] |= (uint8_t)(1u << (y & 7));
}

static void fb_text(int x, int y, const char *text)
{
    for (int i = 0; text[i] && x < OLED_W; i++, x += 8) {
        unsigned char ch = (unsigned char)text[i];
        if (ch > 127) {
            ch = '?';
        }
        const uint8_t *glyph = font8x8_basic[ch];
        for (int row = 0; row < 8; row++) {
            uint8_t bits = glyph[row];
            for (int col = 0; col < 8; col++) {
                if (bits & (1u << col)) {
                    fb_pixel(x + col, y + row);
                }
            }
        }
    }
}

static void fb_flush(void)
{
    oled_cmd(0x21);
    oled_cmd(0x00);
    oled_cmd(0x7F);
    oled_cmd(0x22);
    oled_cmd(0x00);
    oled_cmd(0x07);
    uint8_t chunk[1 + 128];
    chunk[0] = 0x40;
    for (int page = 0; page < 8; page++) {
        memcpy(chunk + 1, s_fb + page * 128, 128);
        i2c_master_transmit(s_dev, chunk, sizeof(chunk), 100);
    }
}

static bool oled_init(void)
{
    i2c_master_bus_config_t bus_cfg = {
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .i2c_port = I2C_NUM_0,
        .scl_io_num = OLED_SCL,
        .sda_io_num = OLED_SDA,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };
    i2c_master_bus_handle_t bus;
    if (i2c_new_master_bus(&bus_cfg, &bus) != ESP_OK) {
        return false;
    }
    uint16_t addr = 0x3C;
    if (i2c_master_probe(bus, addr, 40) != ESP_OK) {
        addr = 0x3D;
        if (i2c_master_probe(bus, addr, 40) != ESP_OK) {
            i2c_del_master_bus(bus);
            return false;
        }
    }
    i2c_device_config_t dev_cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = addr,
        .scl_speed_hz = 400000,
    };
    if (i2c_master_bus_add_device(bus, &dev_cfg, &s_dev) != ESP_OK) {
        i2c_del_master_bus(bus);
        return false;
    }
    const uint8_t init[] = {
        0xAE, 0xD5, 0x80, 0xA8, 0x3F, 0xD3, 0x00, 0x40,
        0x8D, 0x14, 0x20, 0x00, 0xA1, 0xC8, 0xDA, 0x12,
        0x81, 0xCF, 0xD9, 0xF1, 0xDB, 0x40, 0xA4, 0xA6, 0xAF,
    };
    for (size_t i = 0; i < sizeof(init); i++) {
        if (oled_cmd(init[i]) != ESP_OK) {
            return false;
        }
    }
    ESP_LOGI(TAG, "SSD1306 at 0x%02X", addr);
    return true;
}

static void fit(char *dst, size_t n, const char *src)
{
    size_t i = 0;
    if (n == 0) {
        return;
    }
    if (!src) {
        src = "";
    }
    while (src[i] && i + 1 < n) {
        dst[i] = src[i];
        i++;
    }
    dst[i] = '\0';
}

static void oled_task(void *arg)
{
    (void)arg;
    char line[17];
    while (1) {
        router_status_t st;
        status_get(&st);
        const app_config_t *cfg = config_get();
        fb_clear();
        fit(line, sizeof(line), cfg->ap_ssid);
        fb_text(0, 0, line);
        fb_text(0, 8, "192.168.4.1");
        if (!cfg->sta_ssid[0]) {
            fb_text(0, 16, "STA setup");
        } else if (st.sta_got_ip) {
            char wide[24];
            snprintf(wide, sizeof(wide), "STA %.15s", st.sta_ip);
            fit(line, sizeof(line), wide);
            fb_text(0, 16, line);
        } else {
            fb_text(0, 16, "STA joining");
        }
        if (st.wg_up) {
            fb_text(0, 24, "VPN up");
        } else if (cfg->wg_enabled) {
            fb_text(0, 24, "VPN down");
        } else {
            fb_text(0, 24, "VPN off");
        }
        snprintf(line, sizeof(line), "cli %d blk %lu", st.clients, (unsigned long)st.dns_blocked);
        fb_text(0, 32, line);
        snprintf(line, sizeof(line), "heap %lu", (unsigned long)esp_get_free_heap_size());
        fb_text(0, 40, line);
        fb_text(0, 48, st.napt_on ? "NAT on" : "NAT off");
        fb_flush();
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}

void oled_start(void)
{
    if (!oled_init()) {
        ESP_LOGI(TAG, "no SSD1306 on Qwiic, display disabled");
        status_set_oled(false);
        return;
    }
    status_set_oled(true);
    xTaskCreate(oled_task, "oled", 3072, NULL, 2, NULL);
}
