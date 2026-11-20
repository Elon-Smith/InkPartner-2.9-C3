#pragma once
#include "esp_err.h"
#include "freertos/FreeRTOS.h"
struct esp_sntp_config_t {};
#define ESP_SNTP_SERVER_LIST(...) 0
#define ESP_NETIF_SNTP_DEFAULT_CONFIG_MULTIPLE(...) esp_sntp_config_t{}
int esp_netif_sntp_init(const esp_sntp_config_t*);
int esp_netif_sntp_sync_wait(unsigned);
void esp_netif_sntp_deinit();
