#include "check.h"
#include "board/button_logic.h"
using button::Detector;
using button::Event;

TEST(button_debounce_short_and_release) {
  Detector d; d.reset(0,false,false,false);
  CHECK(d.sample(10,true)==Event::None);
  CHECK(d.sample(30,false)==Event::None); // 20ms noise
  CHECK(d.sample(100,false)==Event::None);
  d.sample(200,true); CHECK(d.sample(225,true)==Event::None);
  CHECK(d.sample(500,false)==Event::None);
  CHECK(d.sample(539,false)==Event::None);
  CHECK(d.sample(540,false)==Event::Short);
  CHECK(d.sample(700,false)==Event::None);
}
TEST(button_long_boundary_never_generates_short_on_release) {
  Detector d; d.reset(0,true,false,false); d.sample(25,true);
  CHECK(d.sample(2999,true)==Event::None);
  CHECK(d.sample(3000,true)==Event::Long);
  CHECK(d.suppressRelease());
  CHECK(d.sample(600000,true)==Event::None);
  CHECK(d.sample(600010,false)==Event::None);
  CHECK(d.sample(600050,false)==Event::None);
  CHECK(!d.suppressRelease());
}
TEST(button_gpio_wake_captures_already_released_tap) {
  Detector d; d.reset(100,false,true,false);
  CHECK(d.sample(139,false)==Event::None);
  CHECK(d.sample(140,false)==Event::Short);
}
TEST(button_release_wake_only_rearms_and_accepts_next_press) {
  Detector d; d.reset(0,false,false,true);
  CHECK(d.settlingRelease());
  CHECK(d.sample(40,false)==Event::None);
  CHECK(!d.suppressRelease());
  d.sample(50,true);d.sample(80,true);d.sample(100,false);
  CHECK(d.sample(140,false)==Event::Short);
}
TEST(button_long_wrap_and_release_bounce) {
  Detector d; const uint32_t start=UINT32_MAX-100;
  d.reset(start,true,true,false);
  CHECK(d.sample(start+2999,true)==Event::None);
  CHECK(d.sample(start+3000,true)==Event::Long);
  d.sample(start+3100,false);d.sample(start+3120,true);
  CHECK(d.sample(start+4000,true)==Event::None);
  d.sample(start+4010,false);
  CHECK(d.sample(start+4050,false)==Event::None);
}
TEST(button_context_coalescing_and_long_priority) {
  using button::Context;using button::merge;
  CHECK(merge(Event::None,Event::Short,Context::Updating)==Event::None);
  CHECK(merge(Event::Short,Event::Long,Context::Normal)==Event::Long);
  CHECK(merge(Event::Long,Event::Short,Context::Normal)==Event::Long);
  CHECK(merge(Event::None,Event::Long,Context::Portal)==Event::None);
  CHECK(merge(Event::None,Event::Short,Context::Portal)==Event::Short);
}
