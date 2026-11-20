#pragma once
#include <stdexcept>
constexpr int ESP_OK=0;
#define ESP_LOGE(tag,...) ((void)(tag))
#define ESP_LOGW(tag,...) ((void)(tag))
#define ESP_LOGI(tag,...) ((void)(tag))
#define ESP_ERROR_CHECK(value) do {if((value)!=ESP_OK)throw std::runtime_error("ESP error");}while(0)
