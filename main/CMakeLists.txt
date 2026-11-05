idf_component_register(
    SRCS
        "app_main.c"
        "config_store.c"
        "status.c"
        "wifi_router.c"
        "dns_filter.c"
        "wg_link.c"
        "http_ui.c"
        "oled_status.c"
        "blocklist.c"
        "net_hooks.c"
        "pkt_filter.c"
        "form.c"
        "auth.c"
        "auth_core.c"
    INCLUDE_DIRS "."
    EMBED_FILES "portal.html" "login.html" "setup.html"
    REQUIRES
        esp_wifi
        esp_netif
        esp_event
        nvs_flash
        esp_http_server
        json
        lwip
        driver
        esp_timer
        esp_hw_support
        esp_system
        esp_wireguard
        mbedtls
)

# wg_link.c reads the peer handshake timestamps, which esp_wireguard keeps in
# its private headers (it has no public latest-handshake call).
idf_component_get_property(wg_dir esp_wireguard COMPONENT_DIR)
target_include_directories(${COMPONENT_LIB} PRIVATE "${wg_dir}/src")

idf_component_get_property(lwip_lib lwip COMPONENT_LIB)
target_compile_definitions(${lwip_lib} PRIVATE "ESP_IDF_LWIP_HOOK_FILENAME=\"shrike_hooks.h\"")
target_include_directories(${lwip_lib} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
