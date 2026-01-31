idf_component_register(SRCS "dht11.c" "wifi.c" "main.c"
                       PRIV_REQUIRES spi_flash esp_driver_gpio esp_timer esp_wifi nvs_flash
                       INCLUDE_DIRS "")
