idf_component_register(SRCS "main.c" "led_controller.c" "wifi_station.c"
    INCLUDE_DIRS "."
    REQUIRES esp_driver_gpio esp_driver_rmt esp_driver_spi esp_driver_i2c esp_driver_ledc esp_event esp_netif esp_wifi nvs_flash mqtt)
