#pragma once
using gpio_num_t=int;
constexpr int GPIO_MODE_OUTPUT=1,GPIO_MODE_INPUT=0,GPIO_FLOATING=0,GPIO_PULLUP_ONLY=1;
constexpr int GPIO_INTR_DISABLE=0,GPIO_INTR_LOW_LEVEL=4,GPIO_INTR_HIGH_LEVEL=5;
int gpio_set_level(int,int);int gpio_set_direction(int,int);int gpio_set_pull_mode(int,int);
int gpio_hold_dis(int);int gpio_hold_en(int);void gpio_deep_sleep_hold_dis();void gpio_deep_sleep_hold_en();
int gpio_get_level(int);
int gpio_wakeup_enable(int,int);int gpio_wakeup_disable(int);int gpio_set_intr_type(int,int);
int gpio_sleep_sel_dis(int);int gpio_sleep_sel_en(int);
