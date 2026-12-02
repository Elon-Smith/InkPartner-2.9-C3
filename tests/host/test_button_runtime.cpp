#include "check.h"
#include "board/button.h"
#include "esp_timer.h"
#include <cstdint>
namespace keyfake {
uint32_t now=0,releaseAt=UINT32_MAX;
bool low=false,active=false;
void(*tick)(void*)=nullptr;
void init(bool press=false){now=0;releaseAt=UINT32_MAX;low=press;active=false;}
void advance(uint32_t ms) {
 for(uint32_t end=now+ms;now<end;) {
  ++now;if(now>=releaseAt)low=false;
  if(active&&now%10==0&&tick)tick(nullptr);
 }
}
}
int64_t esp_timer_get_time(){return keyfake::now*1000;}
int gpio_get_level(int){return keyfake::low?0:1;}
void vTaskDelay(unsigned ms){keyfake::advance(ms);}
int esp_timer_create(const esp_timer_create_args_t* a,esp_timer_handle_t* h){keyfake::tick=a->callback;*h=reinterpret_cast<void*>(1);return 0;}
int esp_timer_stop(esp_timer_handle_t){keyfake::active=false;return 0;}
int esp_timer_start_periodic(esp_timer_handle_t,uint64_t us){CHECK(us==10000);keyfake::active=true;return 0;}
TEST(button_runtime_long_entry_release_does_not_exit_portal) {
 using namespace keyfake;init(true);button::begin(true,{});
 CHECK(button::settle()==button::Event::Long);CHECK(now==3000);
 button::setContext(button::Context::Portal);
 low=false;advance(50);CHECK(!button::cancellation().requested());CHECK(button::peek()==button::Event::None);
 low=true;advance(100);low=false;advance(50);
 CHECK(button::cancellation().requested());CHECK(button::take()==button::Event::Short);
}
TEST(button_runtime_short_update_coalesced_long_cancels) {
 using namespace keyfake;init();button::begin(false,{});button::setContext(button::Context::Updating);
 low=true;advance(100);low=false;advance(50);CHECK(button::take()==button::Event::None);
 low=true;advance(3010);CHECK(button::cancellation().requested());CHECK(button::peek()==button::Event::Long);
 button::Retained saved;button::prepareSleep(saved);CHECK(!active);CHECK(saved.waitingForRelease);CHECK(saved.pending==button::Event::Long);
}
TEST(button_runtime_sleep_boundary_preserves_tap_and_release) {
 using namespace keyfake;init(true);button::begin(false,{});releaseAt=100;
 button::Retained saved;button::prepareSleep(saved);
 CHECK(now>=140&&now<=150);CHECK(saved.pending==button::Event::Short);CHECK(!saved.waitingForRelease);
 button::begin(false,saved);CHECK(button::settle()==button::Event::Short);CHECK(button::take()==button::Event::None);
}
TEST(button_runtime_release_rearm_has_no_business_event) {
 using namespace keyfake;init();button::Retained saved;saved.waitingForRelease=true;
 button::begin(true,saved);CHECK(button::settle()==button::Event::None);CHECK(now==40);
 button::prepareSleep(saved);CHECK(!saved.waitingForRelease);CHECK(saved.pending==button::Event::None);
}
TEST(button_runtime_counts_short_presses_during_an_update_when_pages_rotate) {
 using namespace keyfake;init();button::begin(false,{});button::setQueueShorts(true);
 low=true;advance(100);low=false;advance(50);  // before the update: a normal pending press
 button::setContext(button::Context::Updating);  // ... becomes the first counted one
 for(int i=0;i<2;++i){low=true;advance(100);low=false;advance(200);}
 CHECK(button::peek()==button::Event::None);CHECK(!button::cancellation().requested());
 button::Retained saved;button::prepareSleep(saved);
 CHECK(saved.pending==button::Event::Short);CHECK(saved.queued==2);CHECK(!saved.waitingForRelease);
 button::begin(false,saved);CHECK(button::settle()==button::Event::Short);CHECK(button::takeQueued()==2);
 CHECK(button::takeQueued()==0);
 // A long press during the update still wins (setup) and drops the count.
 button::setQueueShorts(true);button::setContext(button::Context::Updating);
 low=true;advance(100);low=false;advance(50);low=true;advance(3010);
 CHECK(button::cancellation().requested());
 button::prepareSleep(saved);CHECK(saved.pending==button::Event::Long);CHECK(saved.queued==0);
 // Never more than kMaxQueued.
 init();button::begin(false,{});button::setQueueShorts(true);button::setContext(button::Context::Updating);
 for(int i=0;i<20;++i){low=true;advance(60);low=false;advance(60);}
 button::prepareSleep(saved);CHECK(saved.queued==button::kMaxQueued-1);CHECK(saved.pending==button::Event::Short);
}
