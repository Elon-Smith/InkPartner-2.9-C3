#pragma once
#include <cstdint>
using EventBits_t = uint32_t;
struct EventGroup { uint32_t bits = 0; };
using EventGroupHandle_t = EventGroup*;
EventGroupHandle_t xEventGroupCreate();
void vEventGroupDelete(EventGroupHandle_t);
EventBits_t xEventGroupSetBits(EventGroupHandle_t, EventBits_t);
EventBits_t xEventGroupClearBits(EventGroupHandle_t, EventBits_t);
EventBits_t xEventGroupWaitBits(EventGroupHandle_t, EventBits_t, bool, bool, uint32_t);
