#pragma once
#include <cstdint>
namespace epd {
struct Pins {int sclk,mosi,cs,dc,rst,busy;};
using IdleHookFn=bool(*)(uint32_t,int,bool);
inline IdleHookFn mockIdleHook=nullptr;  // hook armed by the last beginPanel()
inline int mockResets=0;                 // edges on the reset line (panel recovery)
class SpiBus {public:using IdleHook=IdleHookFn;explicit SpiBus(Pins){}int begin(int){return 0;}void end(){}void setIdleHook(IdleHook h){mockIdleHook=h;}
 void setReset(bool){++mockResets;}void delayMs(uint32_t){}};
}
