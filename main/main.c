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

#include "configuration.h"

#define BIT_COUNT 40

#define EXAMPLE_ESP_MAXIMUM_RETRY 3

struct dht11_measurement
{
    int temperature;
    int humidity;
};

bool value_in_range(int expected, int actual, int range){
    return (actual > expected - range && actual < expected + range);
}

int wait_for_level_change(int pin, int current_level, int* elapsed, int timeout){
    uint64_t start_time = 0;
    uint64_t end_time = 0;

    start_time = esp_timer_get_time();

    int new_level = 0;
    do {
        new_level = gpio_get_level(pin);
        end_time = esp_timer_get_time();
        
        // Protect against hardware issues blocking the programs
        if ((end_time - start_time) > timeout){
            return -1;
        }
    } while (new_level == current_level);

    *elapsed = end_time - start_time;

    return new_level;
}

bool dht11_initialize(int* timestamps){
    // First step: Pull pin low for 18 milliseconds
    gpio_set_direction(DHT11_DATA_PIN, GPIO_MODE_OUTPUT);
    gpio_set_level(DHT11_DATA_PIN, 0);
    vTaskDelay(20 / portTICK_PERIOD_MS);
    
    // Second step: Set pin as input
    gpio_set_direction(DHT11_DATA_PIN, GPIO_MODE_INPUT);
    gpio_set_pull_mode(DHT11_DATA_PIN, GPIO_PULLUP_ONLY);

    // Third step: wait the DHT11 responses
    int current_level = 1;
    int elapsed = 0;

    for (int i = 0; i < 3; i++){
        current_level = wait_for_level_change(DHT11_DATA_PIN, current_level, &elapsed, 2000);
        if (current_level == -1){
            return false;
        }

        *(timestamps + i) = elapsed;
    }
    
    int first_level_change_duration = *(timestamps + 1);
    int second_level_change_duration = *(timestamps + 2);

    // While the DHT11 is pretty accurate, it is not THAT accurate, so we can't check for 80 nanoseconds exactly.
    // Therefore we perform a range check with 20 nanoseconds, so we check for durations between 60 and 100 nanoseconds.
    // There is no specific reason for why I chose 20 nanoseconds beside it feeling like a sweet spot.
    int expected = 80;
    int range = 20;

    bool first_duration_okay = value_in_range(expected, first_level_change_duration, range);
    bool second_duration_okay = value_in_range(expected, second_level_change_duration, range);

    return first_duration_okay && second_duration_okay;
}

void dht11_read_data(int level_change_timings[]){
    portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;
    taskENTER_CRITICAL(&mux);
    int current_level = gpio_get_level(DHT11_DATA_PIN);

    for (int i = 0; i < BIT_COUNT * 2; i++){
        current_level = wait_for_level_change(DHT11_DATA_PIN, current_level, &level_change_timings[i], 500);
    }
    taskEXIT_CRITICAL(&mux);
}

int bits_to_byte(int* bits){
    int result = 0;

    for (int i = 0; i < 8; i++){
        result = result << 1;
        result += *(bits + i);
    }

    return result;
}

bool dht11_parse_data(int level_change_timings[], struct dht11_measurement* measurement){
    int bits[40];

    for (int i = 0; i < BIT_COUNT; i++){
        int level_change_timing = level_change_timings[i * 2 + 1];
        if (level_change_timing > 40){
            bits[i] = 1;
        }else{
            bits[i] = 0;
        }
    }

    int humidity_integer    = bits_to_byte(bits +  0);
    int humidity_decimal    = bits_to_byte(bits +  8);
    int temperature_integer = bits_to_byte(bits + 16);
    int temperature_decimal = bits_to_byte(bits + 24);
    int checksum            = bits_to_byte(bits + 32);

    if (humidity_integer + humidity_decimal + temperature_integer + temperature_decimal != checksum){
        printf("Checksum check failed!\n");
        return false;
    }

    measurement->humidity = humidity_integer;
    measurement->temperature = temperature_integer;

    return true;
}

static EventGroupHandle_t s_wifi_event_group;

#define WIFI_CONNECTED_BIT BIT0
#define WIFI_FAIL_BIT      BIT1

static const char *TAG = "wifi station";
static int s_retry_num = 0;

static void event_handler(void* arg, esp_event_base_t event_base,
                                int32_t event_id, void* event_data)
{
    if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_START) {
        esp_wifi_connect();
    } else if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_DISCONNECTED) {
        if (s_retry_num < EXAMPLE_ESP_MAXIMUM_RETRY) {
            esp_wifi_connect();
            s_retry_num++;
            ESP_LOGI(TAG, "retry to connect to the AP");
            wifi_event_sta_disconnected_t* event = (wifi_event_sta_disconnected_t*) event_data;
            printf("Disconnect reason: %d\n", event->reason);
        } else {
            xEventGroupSetBits(s_wifi_event_group, WIFI_FAIL_BIT);
        }
        ESP_LOGI(TAG,"connect to the AP fail");
    } else if (event_base == IP_EVENT && event_id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t* event = (ip_event_got_ip_t*) event_data;
        ESP_LOGI(TAG, "got ip:" IPSTR, IP2STR(&event->ip_info.ip));
        s_retry_num = 0;
        xEventGroupSetBits(s_wifi_event_group, WIFI_CONNECTED_BIT);
    }
}

bool initialize_wifi(){
    s_wifi_event_group = xEventGroupCreate();
    nvs_flash_init();


    ESP_ERROR_CHECK(esp_netif_init());

    ESP_ERROR_CHECK(esp_event_loop_create_default());
    esp_netif_create_default_wifi_sta();

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));

    esp_event_handler_instance_t instance_any_id;
    esp_event_handler_instance_t instance_got_ip;
    ESP_ERROR_CHECK(esp_event_handler_instance_register(WIFI_EVENT,
                                                        ESP_EVENT_ANY_ID,
                                                        &event_handler,
                                                        NULL,
                                                        &instance_any_id));
    ESP_ERROR_CHECK(esp_event_handler_instance_register(IP_EVENT,
                                                        IP_EVENT_STA_GOT_IP,
                                                        &event_handler,
                                                        NULL,
                                                        &instance_got_ip));

    esp_err_t wifi_error;
    wifi_init_config_t wifi_init_config = WIFI_INIT_CONFIG_DEFAULT();
    wifi_error = esp_wifi_init(&wifi_init_config);
    if (wifi_error != ESP_OK){
        printf("Initializing WiFi failed!\n");
        return false;
    }

    wifi_config_t wifi_config = {
        .sta = {
            .ssid = SSID,
            .password = PASSWORD,
            /* Authmode threshold resets to WPA2 as default if password matches WPA2 standards (password len => 8).
             * If you want to connect the device to deprecated WEP/WPA networks, Please set the threshold value
             * to WIFI_AUTH_WEP/WIFI_AUTH_WPA_PSK and set the password with length and format matching to
             * WIFI_AUTH_WEP/WIFI_AUTH_WPA_PSK standards.
             */
            .threshold.authmode = WIFI_AUTH_WPA_WPA2_PSK,
            .sae_pwe_h2e = WPA3_SAE_PWE_HUNT_AND_PECK,
            .sae_h2e_identifier = "",
        },
    };
    wifi_error = esp_wifi_set_config(WIFI_IF_STA, &wifi_config);
    if (wifi_error != ESP_OK){
        printf("Error setting wifi config\n");
        return false;
    }

    wifi_error = esp_wifi_set_mode(WIFI_MODE_STA);
    if (wifi_error != ESP_OK){
        printf("Error setting WiFi mode\n");
        return false;
    }

    wifi_error = esp_wifi_start();
    if (wifi_error != ESP_OK){
        printf("Error starting WiFi\n");
        return false;
    }

    EventBits_t bits = xEventGroupWaitBits(s_wifi_event_group,
            WIFI_CONNECTED_BIT | WIFI_FAIL_BIT,
            pdFALSE,
            pdFALSE,
            portMAX_DELAY);

    /* xEventGroupWaitBits() returns the bits before the call returned, hence we can test which event actually
     * happened. */
    if (bits & WIFI_CONNECTED_BIT) {
        printf("connected to ap SSID:%s password:%s\n", SSID, PASSWORD);
        return true;
    } else if (bits & WIFI_FAIL_BIT) {
        printf("Failed to connect to SSID:%s, password:%s\n", SSID, PASSWORD);
        return false;
    } else {
        printf("UNEXPECTED EVENT\n");
        return false;
    }
}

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

    int level_changes[BIT_COUNT * 2];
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