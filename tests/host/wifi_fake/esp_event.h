#pragma once
#include <cstdint>
using esp_err_t = int;
constexpr int ESP_OK = 0, ESP_FAIL = -1;
using esp_event_base_t = const char*;
inline constexpr char wifiBase[] = "wifi", ipBase[] = "ip";
inline constexpr esp_event_base_t WIFI_EVENT = wifiBase, IP_EVENT = ipBase;
constexpr int ESP_EVENT_ANY_ID = -1, WIFI_EVENT_STA_CONNECTED = 1, WIFI_EVENT_STA_DISCONNECTED = 2,
 WIFI_EVENT_SCAN_DONE = 3, IP_EVENT_STA_GOT_IP = 4;
using esp_event_handler_t = void (*)(void*, esp_event_base_t, int32_t, void*);
using esp_event_handler_instance_t = void*;
esp_err_t esp_event_handler_instance_register(esp_event_base_t, int, esp_event_handler_t, void*, esp_event_handler_instance_t*);
esp_err_t esp_event_handler_instance_unregister(esp_event_base_t, int, esp_event_handler_instance_t);
