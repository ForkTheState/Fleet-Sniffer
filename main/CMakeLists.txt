idf_component_register(SRCS "main.c"
                    INCLUDE_DIRS "."
                    REQUIRES bt nvs_flash esp_driver_gpio vfs esp_driver_uart driver esp_http_server app_update)
