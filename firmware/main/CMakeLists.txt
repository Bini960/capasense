idf_component_register(SRCS "main.c"
                       INCLUDE_DIRS "."
                       REQUIRES freertos log esp_rom esp_timer esp_driver_gpio esp_driver_ledc
                                esp_driver_i2c esp_adc esp_wifi esp_netif esp_event nvs_flash
                                mqtt cjson)
