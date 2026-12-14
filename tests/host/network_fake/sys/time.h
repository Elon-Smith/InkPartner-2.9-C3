#pragma once
#include <ctime>
inline int settimeofday(const timeval*,void*){return 0;}
inline int gettimeofday(timeval* tv,void*){tv->tv_sec=static_cast<decltype(tv->tv_sec)>(time(nullptr));tv->tv_usec=0;return 0;}
