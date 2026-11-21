#pragma once
#define CONFIG_WEATHER_TIMEZONE "CST-8"
#define CONFIG_LWIP_MAX_SOCKETS 16  // mirrors sdkconfig.defaults
#include <ctime>
inline int setenv(const char*,const char*,int){return 0;}
inline tm* localtime_r(const time_t* t,tm* out){*out=*std::localtime(t);return out;}
