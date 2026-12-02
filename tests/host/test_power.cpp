#include "check.h"
#include "board/power.h"
#include "board/button.h"
#include "board/retained.h"
#include "board/backstop.h"
#include "board/board.h"
#include "board/health.h"
#include "esp_sleep.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "driver/gpio.h"
#include <array>
#include <initializer_list>
namespace fakepower {
struct Sleep {};
uint64_t now=0,lowUntil=0,timer=0,mask=0;
std::array<int,16> pulls{},levels{},holds{};
// Light sleep: per-pin sleep selection (1 = IDF isolation default), wake level.
std::array<int,16> sleepSel{},wakeLevel{},intrType{},selDuring{};
bool gpioWake=false,gpioWakeDuring=false;int lightCalls=0,sleepResult=0,wakePinDuring=-1,wakeLevelDuring=-1;uint64_t timerDuring=0;
bool savedRelease=false;
int saved=0,stops=0;
uint32_t backstopMs=0;int backstopArms=0,backstopDisarms=0;  // RTC watchdog (board/backstop.h)
void (*timerCallback)(void*)=nullptr;                        // the wake watchdog's callback
esp_deepsleep_gpio_wake_up_mode_t gpioMode;
esp_sleep_wakeup_cause_t wake=ESP_SLEEP_WAKEUP_UNDEFINED;
uint32_t extraWakeMask=0;
esp_reset_reason_t reset=ESP_RST_POWERON;
RetainedState state{};
void init(){now=0;lowUntil=0;timer=mask=0;pulls.fill(-1);levels.fill(-1);holds.fill(0);saved=stops=0;state={};
 sleepSel.fill(1);wakeLevel.fill(-1);intrType.fill(0);gpioWake=false;lightCalls=sleepResult=0;power::begin();}
void buttonSleep(){try{power::deepSleepButton();}catch(Sleep&){}CHECK(saved==1);CHECK(stops==1);}
}
namespace button {void prepareSleep(Retained& s){s.waitingForRelease=fakepower::lowUntil>fakepower::now;}}
namespace retained {RetainedState& state(){return fakepower::state;}void save(){++fakepower::saved;fakepower::savedRelease=fakepower::state.button.waitingForRelease;}}
int gpio_set_level(int pin,int level){fakepower::levels[pin]=level;return 0;}
int gpio_set_direction(int,int){return 0;}
int gpio_set_pull_mode(int pin,int pull){fakepower::pulls[pin]=pull;return 0;}
int gpio_hold_dis(int pin){fakepower::holds[pin]=0;return 0;}
int gpio_hold_en(int pin){fakepower::holds[pin]=1;return 0;}
void gpio_deep_sleep_hold_dis(){}void gpio_deep_sleep_hold_en(){}
int gpio_get_level(int){return fakepower::now<fakepower::lowUntil?0:1;}
int gpio_wakeup_enable(int pin,int type){fakepower::wakeLevel[pin]=type;fakepower::intrType[pin]=type;fakepower::sleepSel[pin]=0;return 0;}
int gpio_wakeup_disable(int pin){fakepower::wakeLevel[pin]=-1;fakepower::sleepSel[pin]=1;return 0;}
int gpio_set_intr_type(int pin,int type){fakepower::intrType[pin]=type;return 0;}
int gpio_sleep_sel_dis(int pin){fakepower::sleepSel[pin]=0;return 0;}
int gpio_sleep_sel_en(int pin){fakepower::sleepSel[pin]=1;return 0;}
int esp_sleep_enable_gpio_wakeup(){fakepower::gpioWake=true;return 0;}
int esp_light_sleep_start(){using namespace fakepower;++lightCalls;timerDuring=timer;gpioWakeDuring=gpioWake;selDuring=sleepSel;
 wakePinDuring=-1;for(int pin=0;pin<16;++pin)if(wakeLevel[pin]>=0){wakePinDuring=pin;wakeLevelDuring=wakeLevel[pin];}
 if(sleepResult==0){now+=timer/1000;}
 return sleepResult;}
void vTaskDelay(unsigned ms){fakepower::now+=ms;}
int64_t esp_timer_get_time(){return fakepower::now*1000;}
int esp_timer_create(const esp_timer_create_args_t* a,esp_timer_handle_t* h){fakepower::timerCallback=a->callback;*h=reinterpret_cast<void*>(1);return 0;}
namespace backstop {void arm(uint32_t ms){fakepower::backstopMs=ms;++fakepower::backstopArms;}void disarm(){++fakepower::backstopDisarms;}}
int esp_timer_stop(esp_timer_handle_t){return 0;}int esp_timer_start_once(esp_timer_handle_t,uint64_t){return 0;}
int esp_wifi_stop(){++fakepower::stops;return 0;}
esp_reset_reason_t esp_reset_reason(){return fakepower::reset;}
esp_sleep_wakeup_cause_t esp_sleep_get_wakeup_cause(){return fakepower::wake;}
uint32_t esp_sleep_get_wakeup_causes(){return (1UL<<fakepower::wake)|fakepower::extraWakeMask;}
int esp_sleep_disable_wakeup_source(esp_sleep_wakeup_cause_t){fakepower::timer=fakepower::mask=0;fakepower::gpioWake=false;return 0;}
int esp_sleep_enable_timer_wakeup(uint64_t us){fakepower::timer=us;return 0;}
int esp_deep_sleep_enable_gpio_wakeup(uint64_t mask,esp_deepsleep_gpio_wake_up_mode_t mode){fakepower::mask=mask;fakepower::gpioMode=mode;return 0;}
[[noreturn]]void esp_deep_sleep_start(){throw fakepower::Sleep{};}
TEST(power_button_sleep_has_no_timer_and_retains_pullup) {
 using namespace fakepower;init();timer=60000000;buttonSleep();CHECK(timer==0);CHECK(mask==1);CHECK(gpioMode==ESP_GPIO_WAKEUP_GPIO_LOW);CHECK(!savedRelease);CHECK(pulls[0]==1);
 for(int pin:{4,5,6,7,10}){CHECK(pulls[pin]==0);CHECK(holds[pin]==1);}CHECK(levels[4]==1);CHECK(levels[5]==1);CHECK(levels[10]==1);CHECK(levels[6]==0);CHECK(levels[7]==0);
}
TEST(factory_shipping_only_io0_wake_discards_pending_button_and_timer) {
 using namespace fakepower; init(); timer=60000000; mask=1; gpioWake=true;
 state.button.pending=button::Event::Long;
 try { power::deepSleepShipping(); } catch(Sleep&) {}
 CHECK(timer==0); CHECK(mask==1); CHECK(!gpioWake); CHECK(stops==1);
 CHECK(gpioMode==ESP_GPIO_WAKEUP_GPIO_LOW);CHECK(pulls[0]==1);
 CHECK(state.button.pending==button::Event::None);CHECK(state.button.timerDeadlineUs==0);
 for(int pin:{4,5,6,7,10}) CHECK(holds[pin]==1);
}
TEST(factory_shipping_held_key_waits_release_without_timer) {
 using namespace fakepower;init();lowUntil=UINT64_MAX;
 try { power::deepSleepShipping(); } catch(Sleep&) {}
 CHECK(timer==0);CHECK(mask==1);CHECK(gpioMode==ESP_GPIO_WAKEUP_GPIO_HIGH);
 CHECK(savedRelease);CHECK(state.button.pending==button::Event::None);
}
TEST(power_held_button_sleeps_until_release_and_rearms) {
 using namespace fakepower;init();lowUntil=UINT64_MAX;buttonSleep();CHECK(savedRelease);CHECK(gpioMode==ESP_GPIO_WAKEUP_GPIO_HIGH);CHECK(timer==0);CHECK(pulls[0]==1);
 saved=stops=0;lowUntil=0;power::begin();buttonSleep();CHECK(!savedRelease);CHECK(gpioMode==ESP_GPIO_WAKEUP_GPIO_LOW);CHECK(timer==0);CHECK(pulls[0]==1);
}
TEST(power_timer_and_wake_sources_are_distinct) {
 using namespace fakepower;init();try{power::deepSleep(300);}catch(Sleep&){}CHECK(timer>=299990000&&timer<=300000000);CHECK(mask==1);
 wake=ESP_SLEEP_WAKEUP_TIMER;CHECK(power::wakeSource()==power::WakeSource::Timer);
 wake=ESP_SLEEP_WAKEUP_GPIO;CHECK(power::wakeSource()==power::WakeSource::Button);
 reset=ESP_RST_DEEPSLEEP;CHECK(power::wakeReason()==power::Wake::DeepSleep);
}
TEST(power_pending_press_replayed_and_deadline_preserved) {
 using namespace fakepower;init();state.button.pending=button::Event::Long;
 auto deadline=power::clockUs()+60000000;
 try{power::deepSleepUntil(deadline);}catch(Sleep&){}
 CHECK(timer==1000);CHECK(state.button.timerDeadlineUs==deadline);CHECK(mask==1);
 state.button.pending=button::Event::None;lowUntil=0;
 try{power::deepSleepUntil(deadline);}catch(Sleep&){}
 CHECK(timer>59000000&&timer<=60000000);CHECK(state.button.timerDeadlineUs==deadline);
}
TEST(power_simultaneous_gpio_and_timer_sources_are_not_lost) {
 using namespace fakepower;init();wake=ESP_SLEEP_WAKEUP_TIMER;extraWakeMask=1UL<<ESP_SLEEP_WAKEUP_GPIO;
 CHECK(power::timerWake());CHECK(power::buttonWake());extraWakeMask=0;
}
TEST(power_light_sleep_keeps_epd_lines_driven_and_restores_defaults) {
 using namespace fakepower;init();
 CHECK(power::lightSleep(20,3,true));CHECK(lightCalls==1);CHECK(timerDuring==20000);CHECK(gpioWakeDuring);
 CHECK(wakePinDuring==3);CHECK(wakeLevelDuring==GPIO_INTR_HIGH_LEVEL);CHECK(now==20);
 for(int pin:{4,5,6,7,10}){CHECK(selDuring[pin]==0);CHECK(sleepSel[pin]==1);CHECK(holds[pin]==0);}  // driven, not held
 CHECK(selDuring[0]==1);CHECK(pulls[0]==1);                       // GPIO0 keeps IDF's default handling
 CHECK(wakeLevel[3]==-1);CHECK(intrType[3]==GPIO_INTR_DISABLE);CHECK(!gpioWake);CHECK(timer==0);
 // Fixed delay: timer only, no GPIO wake.
 CHECK(power::lightSleep(10));CHECK(lightCalls==2);CHECK(timerDuring==10000);CHECK(!gpioWakeDuring);CHECK(wakePinDuring==-1);
 CHECK(!power::lightSleep(0));CHECK(lightCalls==2);
 // Deep sleep afterwards is unchanged: lines held, GPIO0 wake only.
 buttonSleep();for(int pin:{4,5,6,7,10}){CHECK(holds[pin]==1);}
 CHECK(mask==1);CHECK(timer==0);
}
TEST(power_light_sleep_reject_and_short_fall_back_without_disabling) {
 using namespace fakepower;init();
 sleepResult=ESP_ERR_SLEEP_REJECT;CHECK(!power::lightSleep(20,3,true));CHECK(now==0);
 sleepResult=ESP_ERR_SLEEP_TOO_SHORT_SLEEP_DURATION;CHECK(!power::lightSleep(10));
 for(int pin:{4,5,6,7,10}){CHECK(sleepSel[pin]==1);}
 CHECK(wakeLevel[3]==-1);
 sleepResult=0;CHECK(power::lightSleep(20,3,true));CHECK(lightCalls==3);
}
TEST(power_light_sleep_api_error_disables_until_next_boot) {
 using namespace fakepower;init();
 sleepResult=-1;CHECK(!power::lightSleep(20,3,true));CHECK(lightCalls==1);
 sleepResult=0;CHECK(!power::lightSleep(20,3,true));CHECK(lightCalls==1);  // caller keeps normal waits
 for(int pin:{4,5,6,7,10}){CHECK(sleepSel[pin]==1);}
 power::begin();CHECK(power::lightSleep(20,3,true));CHECK(lightCalls==2);
}

TEST(power_brownout_is_its_own_wake_class) {
 using namespace fakepower;init();
 reset=ESP_RST_BROWNOUT;CHECK(power::wakeReason()==power::Wake::Brownout);CHECK(!power::resetWasWatchdog());
 reset=ESP_RST_WDT;CHECK(power::wakeReason()==power::Wake::Abnormal&&power::resetWasWatchdog());
 reset=ESP_RST_INT_WDT;CHECK(power::resetWasWatchdog());
 reset=ESP_RST_PANIC;CHECK(power::wakeReason()==power::Wake::Abnormal&&!power::resetWasWatchdog());
 reset=ESP_RST_POWERON;CHECK(power::wakeReason()==power::Wake::PowerOn);
 reset=ESP_RST_DEEPSLEEP;CHECK(power::wakeReason()==power::Wake::DeepSleep);
}
TEST(power_wake_watchdog_hands_over_without_wifi_or_spi_calls) {
 using namespace fakepower;init();health::begin(true);backstopArms=backstopDisarms=0;
 power::armWatchdog(75000);
 // The RTC watchdog backs the software timer up a little later.
 CHECK(backstopArms==1&&backstopMs==75000+15000+75000/16);CHECK(timerCallback!=nullptr);
 bool slept=false;try{timerCallback(nullptr);}catch(Sleep&){slept=true;}
 CHECK(slept);CHECK(stops==0);                      // no esp_wifi_stop from the timer task
 CHECK(timer==1000000&&mask==0);                    // one second, timer only
 CHECK(holds[board::kEpdCs]==1&&holds[board::kEpdRst]==1&&levels[board::kEpdCs]==1);  // pins held as they are
 CHECK(saved==1&&state.forceWeather);CHECK(backstopDisarms==1);
 CHECK(health::takePending()==health::Fault::WakeTimeout);
}
TEST(power_every_deep_sleep_disarms_the_backstop) {
 using namespace fakepower;init();backstopDisarms=0;
 try{power::deepSleep(60);}catch(Sleep&){}CHECK(backstopDisarms==1);
 try{power::deepSleepButton();}catch(Sleep&){}CHECK(backstopDisarms==2);
 try{power::deepSleepShipping();}catch(Sleep&){}CHECK(backstopDisarms==3);
}
