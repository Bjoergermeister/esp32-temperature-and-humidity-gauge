#pragma once

#define DHT11_BIT_COUNT 40

struct dht11_measurement
{
    int temperature;
    int humidity;
};

bool dht11_initialize(int* timestamps);
void dht11_read_data(int level_change_timings[]);
bool dht11_parse_data(int level_change_timings[], struct dht11_measurement* measurement);