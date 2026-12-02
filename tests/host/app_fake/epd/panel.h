#pragma once
#include "epd/spi_bus.h"
#include <cstdint>
#include <vector>
namespace epd {
enum class Model {Wx29=0,Epd2in9d=10};
inline bool mockClockFrame=true;
inline bool mockPanelTimeout=false;
inline std::vector<bool> mockIdleAtRefresh;  // light-sleep hook armed at each refresh
inline Model mockDetected=Model::Epd2in9d;   // panel reported by the unconfigured probe
inline int mockDetectCalls=0;
inline int mockPanelSleeps=0;                // bounded power-offs
inline Model detectModel(SpiBus&){++mockDetectCalls;return mockDetected;}
class Panel {public:void initFull(){}void displayFull(const uint8_t*){mockIdleAtRefresh.push_back(mockIdleHook!=nullptr);mockClockFrame=false;}bool timedOut(){return mockPanelTimeout;}bool sleep(){++mockPanelSleeps;return !mockPanelTimeout;}};
class Epd2in9dPanel:public Panel {public:
 enum class IdleMode{PowerOffStandby};enum class ClockRefresh{Recover,Full,Partial};enum class PartialDrive{ControllerDefault};
 Epd2in9dPanel(SpiBus&,IdleMode){}bool hasClockFrame(){return mockClockFrame;}
 void confirmClockFrame(){mockClockFrame=true;}void invalidateCache(){mockClockFrame=false;}
 ClockRefresh prepareClockFrame(uint8_t*){return mockClockFrame?ClockRefresh::Partial:ClockRefresh::Recover;}
 void initPartial(PartialDrive){}void displayPartial(int,int,int,int,const uint8_t*){mockIdleAtRefresh.push_back(mockIdleHook!=nullptr);}
};
class Wx29Panel:public Panel {public:explicit Wx29Panel(SpiBus&){}void initPartial(){}void displayPartial(int,int,int,int,const uint8_t*){mockIdleAtRefresh.push_back(mockIdleHook!=nullptr);}};
}
