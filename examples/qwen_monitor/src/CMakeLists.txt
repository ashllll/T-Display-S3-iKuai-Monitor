idf_component_register(
    SRCS "main.c" "metrics.c" "screen.c"
         "lcd_driver.c" "lv_port_disp.c"
    INCLUDE_DIRS "."
    REQUIRES esp_wifi esp_netif nvs_flash esp_http_client esp_event esp_timer
             esp_lcd esp_driver_gpio lvgl json)

# Bound recursive parsing on the network task's stack.
idf_component_get_property(json_lib json COMPONENT_LIB)
target_compile_definitions(${json_lib} PRIVATE CJSON_NESTING_LIMIT=24)
