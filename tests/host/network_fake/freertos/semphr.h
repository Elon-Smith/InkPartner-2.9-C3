#pragma once
#include <mutex>
using SemaphoreHandle_t=std::mutex*;
constexpr unsigned portMAX_DELAY=0xffffffff;
inline SemaphoreHandle_t xSemaphoreCreateMutex(){return new std::mutex;}
inline void xSemaphoreTake(SemaphoreHandle_t s,unsigned){s->lock();}
inline void xSemaphoreGive(SemaphoreHandle_t s){s->unlock();}
inline void vSemaphoreDelete(SemaphoreHandle_t s){delete s;}
