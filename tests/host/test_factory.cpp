#include "check.h"
#include "factory/shipping.h"
#include "factory/generated.h"
#include <filesystem>
#include <fstream>
#include <vector>
#include <string>
#include <chrono>
namespace {
std::vector<std::string> events;
int displays, sleeps, begins;
bool displayOk, removeOk, armOk;
std::string fixture() {
 static int index=0;
 static const auto run=std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
 const auto dir=std::filesystem::path(check::path("build/host-tests/factory"))/run/std::to_string(++index);
 std::filesystem::create_directories(dir);
 for (const auto& r:factory::kResources)
   std::filesystem::copy_file(check::path(std::string("assets/fs/")+r.name),dir/r.name,std::filesystem::copy_options::overwrite_existing);
 std::ofstream(dir/"factory.pending",std::ios::binary)<<factory::kMarker;
 events.clear(); displays=sleeps=begins=0;displayOk=removeOk=armOk=true;
 return dir.string();
}
void begin(){++begins;}
bool display(){++displays;return displayOk;}
void event(const char* kind,const char* detail){events.push_back(std::string(kind)+":"+detail);}
void sleep(){++sleeps;}
bool consume(const char* p){return removeOk && factory::consumeMarker(p);}
bool arm(const char* p,const char* a){return armOk && factory::armMarker(p,a);}
const factory::Hooks hooks{begin,display,event,sleep,consume,arm};
}
TEST(factory_power_or_en_waits_until_io0_activation) {
 auto dir=fixture();CHECK(factory::run(dir.c_str(),hooks));
 CHECK(events.size()==4);CHECK(events.back()=="SLEEP_ARMED:gpio0-first-use");
 CHECK(displays==1&&sleeps==1&&begins==1);
 CHECK(!std::filesystem::exists(std::filesystem::path(dir)/"factory.pending"));
 CHECK(std::filesystem::exists(std::filesystem::path(dir)/"factory.sleeping"));
 for(int boot=0;boot<3;++boot) CHECK(factory::run(dir.c_str(),hooks));
 CHECK(displays==1&&sleeps==4);CHECK(events.back()=="WAITING:press-right-io0");
 CHECK(!factory::run(dir.c_str(),hooks,true));CHECK(events.back()=="ACTIVATED:io0-first-use");
 CHECK(!std::filesystem::exists(std::filesystem::path(dir)/"factory.sleeping"));
 CHECK(!factory::run(dir.c_str(),hooks));CHECK(displays==1&&sleeps==4);
}
TEST(factory_corrupt_resource_never_displays_or_consumes_marker) {
 auto dir=fixture();std::ofstream(std::filesystem::path(dir)/"font12",std::ios::binary)<<"damaged";
 CHECK(factory::run(dir.c_str(),hooks));CHECK(displays==0);CHECK(sleeps==1);
 CHECK(events.back()=="FAIL:font12");CHECK(std::filesystem::exists(std::filesystem::path(dir)/"factory.pending"));
}
TEST(factory_checksum_detects_same_size_corruption) {
 auto dir=fixture();std::fstream f(std::filesystem::path(dir)/"font10",std::ios::in|std::ios::out|std::ios::binary);
 f.put('X');f.close();CHECK(factory::run(dir.c_str(),hooks));CHECK(events.back()=="FAIL:font10");CHECK(displays==0);
}
TEST(factory_display_timeout_never_consumes_marker) {
 auto dir=fixture();displayOk=false;CHECK(factory::run(dir.c_str(),hooks));
 CHECK(events.back()=="FAIL:panel-refresh-or-poweroff");CHECK(sleeps==1);
 CHECK(std::filesystem::exists(std::filesystem::path(dir)/"factory.pending"));
}
TEST(factory_marker_removal_failure_is_not_success) {
 auto dir=fixture();CHECK(factory::run(dir.c_str(),hooks));removeOk=false;
 CHECK(factory::run(dir.c_str(),hooks,true));
 CHECK(events.back()=="FAIL:marker-remove");CHECK(sleeps==2);
 CHECK(std::filesystem::exists(std::filesystem::path(dir)/"factory.sleeping"));
 removeOk=true;CHECK(!factory::run(dir.c_str(),hooks,true));
}
TEST(factory_marker_arm_failure_retries_full_validation) {
 auto dir=fixture();armOk=false;CHECK(factory::run(dir.c_str(),hooks));
 CHECK(events.back()=="FAIL:marker-arm");
 CHECK(std::filesystem::exists(std::filesystem::path(dir)/"factory.pending"));
 armOk=true;CHECK(factory::run(dir.c_str(),hooks));CHECK(displays==2);
 CHECK(events.back()=="SLEEP_ARMED:gpio0-first-use");
}
TEST(factory_first_boot_input_never_bypasses_shipping) {
 auto dir=fixture();CHECK(factory::run(dir.c_str(),hooks,true));CHECK(displays==1);
 CHECK(std::filesystem::exists(std::filesystem::path(dir)/"factory.sleeping"));
}
TEST(factory_activation_rechecks_resources_and_keeps_marker_on_failure) {
 auto dir=fixture();CHECK(factory::run(dir.c_str(),hooks));
 std::ofstream(std::filesystem::path(dir)/"font12",std::ios::binary)<<"damaged";
 CHECK(factory::run(dir.c_str(),hooks,true));CHECK(events.back()=="FAIL:font12");
 CHECK(std::filesystem::exists(std::filesystem::path(dir)/"factory.sleeping"));
}
TEST(factory_conflicting_markers_fail_closed) {
 auto dir=fixture();std::ofstream(std::filesystem::path(dir)/"factory.sleeping")<<factory::kMarker;
 CHECK(factory::run(dir.c_str(),hooks,true));CHECK(events.back()=="FAIL:conflicting-markers");CHECK(displays==0);
}
TEST(factory_preserves_existing_customer_configuration) {
 auto dir=fixture();std::ofstream(std::filesystem::path(dir)/"config.json")<<"customer";
 CHECK(factory::run(dir.c_str(),hooks));CHECK(displays==0);CHECK(events.back()=="FAIL:user-config-present");
}
TEST(factory_rejects_malformed_marker) {
 for(const char* bad:{"other release","INKPARTNER_FACTORY_V1\n\n","INKPARTNER_FACTORY_V1\nbad release\n",
                      "INKPARTNER_FACTORY_V2\nink29\n","INKPARTNER_FACTORY_V1\nink29"}) {
  auto dir=fixture();{std::ofstream(std::filesystem::path(dir)/"factory.pending",std::ios::binary)<<bad;}
  CHECK(factory::run(dir.c_str(),hooks));CHECK(displays==0);CHECK(events.back()=="FAIL:marker-invalid");
 }
 auto dir=fixture();{std::ofstream(std::filesystem::path(dir)/"factory.pending",std::ios::binary)
   <<"INKPARTNER_FACTORY_V1\n"<<std::string(65,'a')<<"\n";}
 CHECK(factory::run(dir.c_str(),hooks));CHECK(events.back()=="FAIL:marker-invalid");
}
TEST(factory_board_shipped_by_older_release_survives_app_update) {
 // A stocked board armed by an earlier package, then app-only updated.
 auto dir=fixture();std::filesystem::remove(std::filesystem::path(dir)/"factory.pending");
 {std::ofstream(std::filesystem::path(dir)/"factory.sleeping",std::ios::binary)<<"INKPARTNER_FACTORY_V1\nink29-20261117-r2-io0\n";}
 CHECK(factory::run(dir.c_str(),hooks));CHECK(events.back()=="WAITING:press-right-io0");CHECK(displays==0);
 CHECK(!factory::run(dir.c_str(),hooks,true));CHECK(events.back()=="ACTIVATED:io0-first-use");
 CHECK(!std::filesystem::exists(std::filesystem::path(dir)/"factory.sleeping"));
}
TEST(factory_unfinished_first_use_returns_to_the_label_page) {
 namespace fs=std::filesystem;
 auto dir=fixture();CHECK(factory::run(dir.c_str(),hooks));
 CHECK(!factory::run(dir.c_str(),hooks,true));CHECK(events.back()=="ACTIVATED:io0-first-use");
 // Setup saved nothing: the marker goes back and the shipping sequence repeats.
 CHECK(factory::rearm(dir.c_str()));CHECK(!fs::exists(fs::path(dir)/"factory.tmp"));
 CHECK(factory::run(dir.c_str(),hooks));CHECK(displays==2);CHECK(events.back()=="SLEEP_ARMED:gpio0-first-use");
 CHECK(fs::exists(fs::path(dir)/"factory.sleeping"));
 // Power-on and EN keep waiting; only IO0 starts setup again.
 CHECK(factory::run(dir.c_str(),hooks));CHECK(events.back()=="WAITING:press-right-io0");CHECK(displays==2);
 CHECK(!factory::run(dir.c_str(),hooks,true));CHECK(events.back()=="ACTIVATED:io0-first-use");
}
TEST(factory_rearm_refuses_saved_settings_or_an_existing_marker) {
 namespace fs=std::filesystem;
 for(const char* name:{"config.json","config.bak","config.tmp"}) {
  auto dir=fixture();fs::remove(fs::path(dir)/"factory.pending");
  {std::ofstream(fs::path(dir)/name)<<"customer";}
  CHECK(!factory::rearm(dir.c_str()));CHECK(!fs::exists(fs::path(dir)/"factory.pending"));
 }
 auto dir=fixture();CHECK(!factory::rearm(dir.c_str()));  // pending marker already there
 CHECK(factory::run(dir.c_str(),hooks));CHECK(!factory::rearm(dir.c_str()));  // armed marker
 CHECK(!fs::exists(fs::path(dir)/"factory.tmp"));CHECK(!fs::exists(fs::path(dir)/"factory.pending"));
}
