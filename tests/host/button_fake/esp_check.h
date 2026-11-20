#pragma once
#include <stdexcept>
#define ESP_ERROR_CHECK(value) do {if((value)!=0)throw std::runtime_error("ESP error");}while(0)
