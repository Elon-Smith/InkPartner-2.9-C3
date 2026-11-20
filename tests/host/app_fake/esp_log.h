#pragma once
#include <stdexcept>
constexpr int ESP_OK=0;
template<class...T>void mockLog(T...){}
#define ESP_LOGE(...) mockLog(__VA_ARGS__)
#define ESP_LOGW(...) mockLog(__VA_ARGS__)
#define ESP_LOGI(...) mockLog(__VA_ARGS__)
#define ESP_ERROR_CHECK(value) do{if((value)!=ESP_OK)throw std::runtime_error("driver failure");}while(0)
inline const char* esp_err_to_name(int){return "mock error";}
using esp_err_t=int;
