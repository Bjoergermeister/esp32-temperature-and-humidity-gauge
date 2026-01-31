#include <stdio.h>
#include "esp_err.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "esp_log.h"
#include "rom/ets_sys.h"
#include "driver/gpio.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs_flash.h"

#include "dht11.h"
#include "wifi.h"
#include "configuration.h"

void app_main(void)
{
    gpio_reset_pin(DHT11_DATA_PIN);
    gpio_set_direction(DHT11_DATA_PIN, GPIO_MODE_INPUT);
    gpio_set_pull_mode(DHT11_DATA_PIN, GPIO_PULLUP_ONLY);
    gpio_set_level(DHT11_DATA_PIN, 1);
    
    // For some reason, I'm always measuring one very short duration for a level change (usually less than 10 nanoseconds)
    // before the expected double 80 nanoseconds. I'm not entirely sure why, but it's there. Therefore, I measure three instead of
    // two level changes and just ignore the first one.
    int timestamps[3];
    bool success = dht11_initialize(timestamps);
    if (success == false){
        printf("Initialization failed (timings were %d and %d)\n", timestamps[1], timestamps[2]);
        return;
    }

    int level_changes[DHT11_BIT_COUNT * 2];
    dht11_read_data(level_changes);

    struct dht11_measurement measurement;
    success = dht11_parse_data(level_changes, &measurement);
    if (success == false){
        printf("Parsing sensor data failed");
        return;
    }

    printf("Humidity: %d\n", measurement.humidity);
    printf("Temperature: %d\n", measurement.temperature);

    success = initialize_wifi();
    if (success == false){
        printf("Initializing wifi failed\n");
        return;
    }
    printf("No errors detected!\n");
}