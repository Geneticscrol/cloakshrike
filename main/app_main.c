#include <stdio.h>
#include "driver/gpio.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_event.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs_flash.h"

#include "auth.h"
#include "config_store.h"
#include "dns_filter.h"
#include "http_ui.h"
#include "oled_status.h"
#include "status.h"
#include "wg_link.h"
#include "wifi_router.h"

static const char *TAG = "shrike";

void shrike_filter_keep(void);

static void led_task(void *arg)
{
    (void)arg;
    gpio_set_direction(GPIO_NUM_21, GPIO_MODE_OUTPUT);
    while (1) {
        router_status_t st;
        status_get(&st);
        if (st.wg_up) {
            gpio_set_level(GPIO_NUM_21, 1);
            vTaskDelay(pdMS_TO_TICKS(70));
            gpio_set_level(GPIO_NUM_21, 0);
            vTaskDelay(pdMS_TO_TICKS(70));
            gpio_set_level(GPIO_NUM_21, 1);
            vTaskDelay(pdMS_TO_TICKS(70));
            gpio_set_level(GPIO_NUM_21, 0);
            vTaskDelay(pdMS_TO_TICKS(700));
        } else if (st.sta_got_ip) {
            gpio_set_level(GPIO_NUM_21, 1);
            vTaskDelay(pdMS_TO_TICKS(1000));
        } else if (st.sta_connected) {
            gpio_set_level(GPIO_NUM_21, 1);
            vTaskDelay(pdMS_TO_TICKS(120));
            gpio_set_level(GPIO_NUM_21, 0);
            vTaskDelay(pdMS_TO_TICKS(120));
        } else {
            gpio_set_level(GPIO_NUM_21, 1);
            vTaskDelay(pdMS_TO_TICKS(80));
            gpio_set_level(GPIO_NUM_21, 0);
            vTaskDelay(pdMS_TO_TICKS(900));
        }
    }
}

static void button_task(void *arg)
{
    (void)arg;
    gpio_set_direction(GPIO_NUM_0, GPIO_MODE_INPUT);
    gpio_set_pull_mode(GPIO_NUM_0, GPIO_PULLUP_ONLY);
    int held = 0;
    vTaskDelay(pdMS_TO_TICKS(2000));
    while (1) {
        if (gpio_get_level(GPIO_NUM_0) == 0) {
            held++;
            if (held == 50) {
                ESP_LOGW(TAG, "BOOT held, factory reset");
                config_factory_reset();
                auth_forget();
                esp_restart();
            }
        } else {
            held = 0;
        }
        vTaskDelay(pdMS_TO_TICKS(100));
    }
}

static void heartbeat_task(void *arg)
{
    (void)arg;
    while (1) {
        vTaskDelay(pdMS_TO_TICKS(30000));
        router_status_t st;
        status_get(&st);
        const app_config_t *cfg = config_get();
        ESP_LOGI(TAG, "sta %s ip %s wg %s napt %s clients %d dns %lu/%lu heap %lu",
                 cfg->sta_ssid[0] ? (st.sta_got_ip ? "up" : "down") : "setup",
                 st.sta_ip,
                 st.wg_up ? "up" : "down",
                 st.napt_on ? "on" : "off",
                 st.clients,
                 (unsigned long)st.dns_blocked,
                 (unsigned long)st.dns_queries,
                 (unsigned long)esp_get_free_heap_size());
    }
}

void app_main(void)
{
    shrike_filter_keep();
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ESP_ERROR_CHECK(nvs_flash_init());
    } else {
        ESP_ERROR_CHECK(err);
    }

    config_load();
    auth_init();
    status_init();
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    ESP_ERROR_CHECK(wifi_router_start());
    ESP_ERROR_CHECK(dns_filter_start());
    ESP_ERROR_CHECK(http_ui_start());
    ESP_ERROR_CHECK(wg_link_start());
    oled_start();
    xTaskCreate(led_task, "led", 2048, NULL, 3, NULL);
    xTaskCreate(button_task, "btn", 3072, NULL, 3, NULL);
    xTaskCreate(heartbeat_task, "beat", 3072, NULL, 2, NULL);

    const app_config_t *cfg = config_get();
    ESP_LOGI(TAG, "ShrikeFi VPN router ready");
    ESP_LOGI(TAG, "Join \"%s\" and open http://192.168.4.1/", cfg->ap_ssid);
    if (strlen(cfg->ap_pass) >= 8) {
        ESP_LOGI(TAG, "AP password is the one saved in config (default shrikevpn)");
    }
    ESP_LOGI(TAG, "Hold BOOT 5 seconds to factory reset. Dashboard can deep-sleep; BOOT wakes.");
}
