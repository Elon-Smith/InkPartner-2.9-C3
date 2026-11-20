#pragma once
#include <cstdint>
#include <cstring>
namespace epd {
constexpr int kWidth=128,kHeight=296,kFrameBytes=4736;
class Canvas {uint8_t frame[kFrameBytes]{};public:explicit Canvas(const char*){}uint8_t* buffer(){return frame;}void clear(){memset(frame,255,sizeof(frame));}void drawText(int,int,const char*){};};
}
