#include "check.h"
#include "custom_fake.h"
#include "board/battery.h"
#include "board/faultlog.h"
#include "board/health.h"
#include "board/power.h"
#include "board/button.h"
#include "board/retained.h"
#include "config/app_config.h"
#include "net/time_sync.h"
#include "portal/portal.h"
#include "ui/layout.h"
#include "ui/pages.h"
#include "ui/power_screens.h"
#include "weather/weather.h"
#include "weather/snapshot.h"
#include "ui/frame_cache.h"
#include "calendar/cn_calendar.h"
#include "net/https.h"
#include "epd/panel.h"
#include "esp_littlefs.h"
#include <algorithm>
#include <deque>
#include <map>
#include <stdexcept>
extern "C" void app_main();
namespace appfake {
constexpr uint32_t epoch=1700006400;
struct Sleep{uint32_t seconds;bool button;};
RetainedState state;
AppConfig cfg;
uint32_t now;
bool valid,fsOk,haveConfig,pressed,gpio,saved,fetchOk,portalReady;
int connects,fetches,portals,clockDraws,mounts;
int portalModel;  // screen model the setup page starts with
button::Event input;
button::Context inputContext;
bool cancelConnect, cancelFetch;
bool radio;  // Wi-Fi started (station connect or portal AP), as wifi::running()
int newsRequests;
bool newsOk, cancelNews;
std::string displayedMessage;
bool timerAlso;
bool ntpOk;
uint32_t serverTime;
portal::Exit portalExit;
battery::Reading supply;     // what battery::sample() reports
int supplySamples;
int stockFetches; size_t stockSeries; bool stockOk;
bool radioAtSample;
struct Icon{uint8_t bars;std::string page;};  // page: layout drawn just before
std::vector<Icon> icons;
uint32_t portalTimeout;
power::Wake reset;
std::deque<wifi::ConnectStatus> connections;
std::vector<std::string> pages;
std::vector<health::Fault> faults;  // faultlog::record calls
bool resetWatchdog;                 // power::resetWasWatchdog
struct Kept{uint32_t hash,shownAt,until;};  // stock pictures by page (frame_cache fake)
std::map<uint8_t,Kept> kept;int keptSaves;
void init(){
 input=button::Event::None; inputContext=button::Context::Normal; cancelConnect=cancelFetch=timerAlso=false;
 portalExit=portal::Exit::Timeout;
 state={};cfg={};now=epoch+9*3600+58*60;valid=fsOk=haveConfig=true;
 pressed=gpio=saved=fetchOk=portalReady=false;connects=fetches=portals=clockDraws=mounts=0;portalTimeout=0;reset=power::Wake::DeepSleep;
 state.settingsValid=true;state.timeValid=true;state.clockFrameReady=true;state.model=10;state.showTime=1;state.endHour=24;state.sleepMinutes=60;state.forceWeather=true;
 cfg.wifiSsid="saved";cfg.wifiPassword="password";cfg.locationId="101010100";cfg.locationAuto=false;cfg.locationName="test";cfg.showTime=1;cfg.epdModel=10;
 connections.clear();pages.clear();epd::mockClockFrame=true;epd::mockPanelTimeout=false;
 radio=false;epd::mockIdleHook=nullptr;epd::mockIdleAtRefresh.clear();
 portalModel=-1;epd::mockDetected=epd::Model::Epd2in9d;epd::mockDetectCalls=0;
 newsRequests=0;newsOk=cancelNews=false;displayedMessage.clear();
 ntpOk=true;serverTime=0;
 supply={true,3900,false};supplySamples=0;radioAtSample=false;icons.clear();
 stockFetches=0;stockSeries=0;stockOk=true;
 kept.clear();keptSaves=0;
 faults.clear();resetWatchdog=false;health::begin(true);epd::mockPanelSleeps=0;epd::mockResets=0;
}
Sleep run(){try{app_main();}catch(Sleep s){return s;}throw std::runtime_error("app returned");}
void dormant(){state.offline.mode=offline::Mode::ButtonSleep;state.clockFrameReady=false;gpio=true;input=button::Event::Short;}
}
namespace retained {
RetainedState& state(){return appfake::state;}
bool load(bool deep){if(deep&&appfake::valid)return true;appfake::state={};appfake::state.forceWeather=true;return false;}
void save(){}
}
namespace button {
uint8_t queuedFake=0;bool queueFake=false;
void begin(bool,const Retained& saved){queuedFake=saved.queued;queueFake=false;if(saved.pending!=Event::None)appfake::input=saved.pending;else if(saved.waitingForRelease)appfake::input=Event::None;}
void setQueueShorts(bool on){queueFake=on;if(!on)queuedFake=0;}
uint8_t takeQueued(){auto q=queuedFake;queuedFake=0;return q;}
void setContext(Context c){appfake::inputContext=c;}
Event peek(){return appfake::input;}
Event take(){auto e=appfake::input;appfake::input=Event::None;return e;}
Event settle(){return take();}
bool cancelled(void*){return appfake::input==Event::Long;}
operation::Cancel cancellation(){return {cancelled,nullptr};}
}
namespace power {
[[noreturn]] void deepSleepShipping(){throw appfake::Sleep{0,true};}
void begin(){}Wake wakeReason(){return appfake::reset;}
WakeSource wakeSource(){return appfake::gpio?WakeSource::Button:WakeSource::Timer;}
bool buttonWake(){return appfake::gpio;}bool timerWake(){return !appfake::gpio||appfake::timerAlso;}
int64_t clockUs(){return static_cast<int64_t>(appfake::now)*1000000;}
const char* resetReasonName(){return "fake";}bool resetWasWatchdog(){return appfake::resetWatchdog;}bool buttonPressed(){return appfake::pressed;}bool buttonReleased(uint32_t){return !appfake::pressed;}
void armWatchdog(uint32_t,void(*)()){}
bool lightSleep(uint32_t,int,bool){return true;}
[[noreturn]]void deepSleep(uint32_t seconds){appfake::state.button.pending=button::peek();appfake::state.button.waitingForRelease=appfake::pressed;throw appfake::Sleep{seconds,false};}
[[noreturn]]void deepSleepUntil(int64_t until){deepSleep((until-clockUs())/1000000);}
[[noreturn]]void deepSleepButton(){appfake::state.button.waitingForRelease=appfake::pressed;appfake::state.button.pending=button::peek();throw appfake::Sleep{0,true};}
}
namespace faultlog {
void record(health::Fault fault,uint32_t,uint16_t){appfake::faults.push_back(fault);}
void print(){}
bool injectOnce(uint8_t){return false;}
}
namespace battery {Reading sample(){++appfake::supplySamples;appfake::radioAtSample=appfake::radio;return appfake::supply;}}
namespace config {bool load(const char*,AppConfig& cfg){cfg=appfake::cfg;return appfake::haveConfig;}bool save(const char*,const AppConfig&){return true;}}
bool AppConfig::weatherReady() const{return true;}uint32_t AppConfig::weatherHash() const{return 1;}
namespace wifi {
size_t pagesAtConnect=0;
ConnectResult connect(const std::string&,const std::string&,WifiHint&,operation::Cancel){++appfake::connects;appfake::radio=true;pagesAtConnect=appfake::pages.size();
if(appfake::cancelConnect){appfake::input=button::Event::Long;appfake::cancelConnect=false;return {ConnectStatus::Cancelled};}CHECK(!appfake::connections.empty());if(appfake::connections.empty())return {};auto r=appfake::connections.front();appfake::connections.pop_front();return {r};}
void stop(){appfake::radio=false;}bool running(){return appfake::radio;}std::string hotspotName(){return "EPD29-TEST";}
}
namespace timesync {
void applyTimezone(){}uint32_t now(){return appfake::now;}void set(uint32_t t){appfake::now=t;}operation::Result syncNtp(uint32_t,operation::Cancel){return appfake::ntpOk?operation::Result::Ok:operation::Result::Failed;}
LocalTime local(uint32_t t){uint32_t day=(t-appfake::epoch)%86400;return {int(day/3600),int(day%3600/60),int(day%60)};}
}
namespace weather {Result fetch(const AppConfig&,uint32_t,uint32_t,operation::Cancel){++appfake::fetches;Result r;
if(appfake::cancelFetch){appfake::input=button::Event::Long;appfake::cancelFetch=false;r.cancelled=true;return r;}r.ok=appfake::fetchOk;r.serverTime=appfake::serverTime;r.location.id=appfake::cfg.locationId;r.location.name=appfake::cfg.locationName;r.data.message="天气摘要";return r;}}
HttpResponse httpsNewsGet(uint32_t budget,const HttpStream& stream,operation::Cancel) {
 using namespace appfake;++newsRequests;CHECK(radio);CHECK(budget==4000);
 HttpResponse r;
 if(cancelNews){input=button::Event::Long;r.cancelled=true;return r;}
 if(!newsOk)return r;
 const std::string body="<rss><channel><item><title>今日综合要闻</title><pubDate>Wed, 15 Nov 2023 08:00:00 GMT</pubDate></item></channel></rss>";
 r.status=200;r.transportOk=stream.consume(stream.context,body.data(),body.size())==HttpBodyAction::Complete;return r;
}
namespace portal {
Exit run(AppConfig& cfg,bool,const char*,uint32_t timeout,Complete complete,Ready ready,operation::Cancel){++appfake::portals;appfake::portalModel=cfg.epdModel;appfake::portalTimeout=timeout;appfake::portalReady=true;appfake::radio=true;if(ready)ready();appfake::now+=timeout/1000;if(appfake::saved&&complete)complete(cfg,{});appfake::portalReady=false;appfake::radio=false;return appfake::saved?Exit::Saved:appfake::portalExit;}
}
namespace ui {
bool messageFits(const epd::Canvas&,bool,const std::string& t){return t!="TOO-LONG";}
void drawClockDigits(epd::Canvas&,const char*){++appfake::clockDraws;}void clearClockArea(epd::Canvas&){}
void drawWeatherWithClock(epd::Canvas&,const WeatherData& w,const char*){appfake::pages.push_back("weather-clock");appfake::displayedMessage=w.message;}
void drawWeatherOnly(epd::Canvas&,const WeatherData& w){appfake::pages.push_back("weather-only");appfake::displayedMessage=w.message;}
void drawWeatherFailed(epd::Canvas&){appfake::pages.push_back("weather-failed");}
void drawWifiFailed(epd::Canvas&){appfake::pages.push_back("wifi-failed");}
bool drawPortal(epd::Canvas&,const std::string&){CHECK(appfake::portalReady);appfake::pages.push_back("portal");return true;}
void drawPortalEnded(epd::Canvas&){appfake::pages.push_back("portal-ended");}
void drawSleeping(epd::Canvas&){appfake::pages.push_back("sleeping");}
void drawLowBattery(epd::Canvas&){appfake::pages.push_back("low-battery");}
void drawStorageFault(epd::Canvas&){appfake::pages.push_back("storage-fault");}
void drawReconnecting(epd::Canvas&,bool){appfake::pages.push_back("connecting");}
void drawConnectedWeatherFailed(epd::Canvas&){appfake::pages.push_back("internet-failed");}
void drawBatteryIcon(epd::Canvas&,uint8_t bars){appfake::icons.push_back({bars,appfake::pages.empty()?std::string():appfake::pages.back()});}
}
namespace ui {
void drawCalendar(epd::Canvas&,const cal::Date&){appfake::pages.push_back("calendar");}
bool drawFeaturePage(epd::Canvas&,uint8_t page,const AppConfig&,uint32_t,const uint8_t*){if(page<4||page>7)return false;appfake::pages.push_back("feature-"+std::to_string(page));return true;}
void drawStockChart(epd::Canvas&,const stock::Quote&,const stock::Series&,uint32_t){appfake::pages.push_back("stock-chart");}
void drawStockList(epd::Canvas&,const std::vector<stock::Quote>& q,const std::vector<stock::Series>&,uint32_t){appfake::pages.push_back("stock-list-"+std::to_string(q.size()));}
void drawStockFailed(epd::Canvas&){appfake::pages.push_back("stock-failed");}
}
namespace stock {
Result fetch(const std::vector<std::string>& codes,size_t series,uint32_t,operation::Cancel){
 using namespace appfake;++stockFetches;stockSeries=series;CHECK(radio);Result r;if(!stockOk)return r;
 for(const auto& c:codes){Quote q;q.code=c;q.name="测试";q.price="10.00";q.prevCloseValue=10;q.stamp="20231115150000";r.quotes.push_back(q);}
 r.series.resize(r.quotes.size());r.ok=true;r.failure=weather::Failure::None;return r;}
}
namespace frame_cache {
bool save(const char*,uint8_t page,uint32_t hash,uint32_t shownAt,uint32_t until,const uint8_t*,size_t size){
 using namespace appfake;CHECK(size==4736);CHECK(!radio);kept[page]={hash,shownAt,until};++keptSaves;return true;}
bool load(const char*,uint8_t page,uint32_t hash,uint32_t now,uint8_t*,size_t,uint32_t& until){
 using namespace appfake;auto it=kept.find(page);
 if(it==kept.end()||it->second.hash!=hash||now<it->second.shownAt||now>=it->second.until)return false;
 until=it->second.until;pages.push_back("stock-kept-"+std::to_string(page));return true;}
}
int esp_vfs_littlefs_register(const esp_vfs_littlefs_conf_t* cfg){++appfake::mounts;CHECK(!cfg->format_if_mount_failed);return appfake::fsOk?0:1;}
int esp_littlefs_info(const char*,size_t* total,size_t* used){*total=*used=0;return 0;}
int64_t esp_timer_get_time(){return static_cast<int64_t>(appfake::now)*1000000;}
void vTaskDelay(unsigned){}
TEST(app_missing_network_waits_five_minutes_across_weather_hours) {
 using namespace appfake;init();cfg.endHour=state.endHour=10;connections={wifi::ConnectStatus::NetworkNotFound,wifi::ConnectStatus::NetworkNotFound};
 auto sleep=run();CHECK(!sleep.button);CHECK(connects==1);CHECK(state.offline.mode==offline::Mode::RetryPending);auto due=state.offline.retryAt;int firstMounts=mounts;
 while(now+sleep.seconds<due){now+=sleep.seconds;sleep=run();CHECK(connects==1);CHECK(mounts==firstMounts);CHECK(!sleep.button);CHECK(sleep.seconds>0);}
 now=due;sleep=run();CHECK(sleep.button);CHECK(connects==2);CHECK(state.offline.mode==offline::Mode::ButtonSleep);CHECK(pages.back()=="sleeping");CHECK(clockDraws>0);CHECK(fetches==0);
}
TEST(app_cold_unknown_time_and_lost_clock_frame_wait_without_inventing_time) {
 using namespace appfake;init();valid=false;reset=power::Wake::PowerOn;connections={wifi::ConnectStatus::NetworkNotFound};auto sleep=run();CHECK(sleep.seconds==300);CHECK(clockDraws==0);CHECK(pages.empty());
 init();state.offline={offline::Mode::RetryPending,now+300};state.clockFrameReady=false;state.timeValid=false;sleep=run();CHECK(sleep.seconds==300);CHECK(connects==0);CHECK(mounts==0);CHECK(clockDraws==0);
}
TEST(app_nonabsence_retry_resumes_old_backoff) {
 using namespace appfake;
 for(auto result:{wifi::ConnectStatus::AuthFailed,wifi::ConnectStatus::IpTimeout,wifi::ConnectStatus::Timeout,wifi::ConnectStatus::DriverError}) {
  init();state.offline={offline::Mode::RetryPending,now};connections={result};auto sleep=run();CHECK(!sleep.button);CHECK(state.offline.mode==offline::Mode::Normal);CHECK(state.network.failures==1);CHECK(portals==0);
 }
}
TEST(app_manual_reconnect_timeout_and_release_flow) {
 using namespace appfake;init();dormant();connections={wifi::ConnectStatus::NetworkNotFound};auto sleep=run();CHECK(sleep.button);CHECK(portalTimeout==300000);CHECK((pages==std::vector<std::string>{"connecting","portal","sleeping"}));CHECK(!state.clockFrameReady);
 init();dormant();state.button.waitingForRelease=true;sleep=run();CHECK(sleep.button);CHECK(connects==0);CHECK(portals==0);CHECK(pages.empty());CHECK(mounts==0);
}
TEST(app_manual_internet_failure_never_opens_portal) {
 using namespace appfake;init();dormant();connections={wifi::ConnectStatus::Connected};auto sleep=run();CHECK(!sleep.button);CHECK(connects==1);CHECK(fetches==1);CHECK(portals==0);CHECK(state.offline.mode==offline::Mode::Normal);CHECK(pages.front()=="connecting");CHECK(pages.back()=="internet-failed");CHECK(!state.clockFrameReady);
}
TEST(app_manual_saved_setup_restores_clock_and_fs_fault_keeps_button) {
 using namespace appfake;init();dormant();saved=true;connections={wifi::ConnectStatus::NetworkNotFound};auto sleep=run();CHECK(!sleep.button);CHECK(state.offline.mode==offline::Mode::Normal);CHECK(state.clockFrameReady);CHECK(pages.back()=="weather-clock");
 init();dormant();fsOk=false;sleep=run();CHECK(sleep.button);CHECK(connects==0);CHECK(portals==0);CHECK(pages.back()=="sleeping");
}
TEST(app_second_attempt_success_restores_weather_outside_hours) {
 using namespace appfake;init();now+=600;cfg.endHour=state.endHour=10;state.offline={offline::Mode::RetryPending,now};fetchOk=true;
 connections={wifi::ConnectStatus::Connected};auto sleep=run();CHECK(!sleep.button);CHECK(connects==1);CHECK(fetches==1);CHECK(state.offline.mode==offline::Mode::Normal);CHECK(state.clockFrameReady);CHECK((pages==std::vector<std::string>{"weather-clock"}));
}
TEST(app_normal_held_button_opens_setup_only_once) {
 using namespace appfake;init();pressed=true;input=button::Event::Long;saved=true;auto sleep=run();CHECK(portals==1);CHECK(state.button.waitingForRelease);CHECK(!sleep.button);
 now+=sleep.seconds;sleep=run();CHECK(portals==1);CHECK(connects==0);CHECK(!sleep.button);
 pressed=false;now+=sleep.seconds;run();CHECK(!state.button.waitingForRelease);CHECK(portals==1);
}
TEST(app_sleep_panel_fault_still_keeps_button_recovery) {
 using namespace appfake;init();dormant();epd::mockPanelTimeout=true;auto sleep=run();CHECK(sleep.button);CHECK(connects==0);CHECK(portals==0);CHECK(!state.clockFrameReady);
}
TEST(app_automatic_fs_fault_does_not_enter_missing_network_sleep) {
 using namespace appfake;init();fsOk=false;state.offline={offline::Mode::RetryPending,now};auto sleep=run();
 CHECK(!sleep.button);CHECK(sleep.seconds==3600);CHECK(state.offline.mode==offline::Mode::Normal);CHECK(connects==0);CHECK(portals==0);
 // The only thing drawn is the built-in "resources damaged" notice (2026-12-01).
 CHECK((pages==std::vector<std::string>{"storage-fault"}));
}
TEST(app_short_refresh_ignores_hours_interval_and_ordinary_backoff) {
 using namespace appfake;init();input=button::Event::Short;gpio=true;fetchOk=true;
 state.endHour=cfg.endHour=1;state.forceWeather=false;state.nextWeather=now+7200;
 state.network={3,now+3600};
 state.weather={static_cast<uint8_t>(weather::Failure::Transient),2,now+3600,1};
 connections={wifi::ConnectStatus::Connected};
 run();CHECK(connects==1);CHECK(fetches==1);CHECK(portals==0);CHECK(state.network.failures==0);CHECK(state.clockFrameReady);
}
TEST(app_short_refresh_obeys_rate_limit) {
 using namespace appfake;init();input=button::Event::Short;gpio=true;
 state.weather={static_cast<uint8_t>(weather::Failure::RateLimited),1,now+300,1};
 run();CHECK(connects==0);CHECK(fetches==0);CHECK(portals==0);
}
TEST(app_long_from_normal_or_dormant_opens_ten_minutes_without_connect) {
 using namespace appfake;
 for(bool sleepFirst:{false,true}) {
  init();if(sleepFirst)dormant();input=button::Event::Long;saved=true;
  run();CHECK(portals==1);CHECK(portalTimeout==600000);CHECK(connects==0);CHECK(state.offline.mode==offline::Mode::Normal);
 }
}
TEST(app_no_config_cancel_waits_for_button_and_reopens) {
 using namespace appfake;init();valid=false;reset=power::Wake::PowerOn;haveConfig=false;
 portalExit=portal::Exit::Cancelled;auto sleep=run();
 CHECK(sleep.button);CHECK(state.setupRequired);CHECK(pages.back()=="portal-ended");
 valid=true;reset=power::Wake::DeepSleep;input=button::Event::Short;gpio=true;saved=true;
 sleep=run();CHECK(!sleep.button);CHECK(!state.setupRequired);CHECK(portals==2);CHECK(portalTimeout==600000);
}
TEST(app_unconfigured_pages_probe_panel_and_preselect_a01) {
 using namespace appfake;init();valid=false;reset=power::Wake::PowerOn;haveConfig=false;
 epd::mockDetected=epd::Model::Wx29;portalExit=portal::Exit::Cancelled;
 auto sleep=run();CHECK(sleep.button);CHECK(portalModel==0);CHECK(epd::mockDetectCalls==1);
 CHECK(pages.size()==2&&pages[0]=="portal"&&pages[1]=="portal-ended");
 // A configured panel is never probed, on weather or minute wakes.
 init();fetchOk=true;connections.assign(4,wifi::ConnectStatus::Connected);sleep=run();
 for(int i=0;i<3;++i){now+=sleep.seconds;sleep=run();}
 CHECK(epd::mockDetectCalls==0);
 // Saved setup keeps the configured model in the portal.
 init();cfg.epdModel=0;cfg.epdType="wx29";input=button::Event::Long;gpio=true;portalExit=portal::Exit::Cancelled;
 connections={wifi::ConnectStatus::Connected};
 run();CHECK(portalModel==0);CHECK(epd::mockDetectCalls==0);
}
TEST(app_cancel_portal_restores_original_config_or_dormancy) {
 using namespace appfake;init();input=button::Event::Long;portalExit=portal::Exit::Cancelled;
 connections={wifi::ConnectStatus::Connected};fetchOk=true;
 auto sleep=run();CHECK(!sleep.button);CHECK(fetches==1);CHECK(pages.back()=="weather-clock");
 init();dormant();input=button::Event::Long;portalExit=portal::Exit::Cancelled;
 sleep=run();CHECK(sleep.button);CHECK(connects==0);CHECK(pages.back()=="sleeping");
}
TEST(app_network_cancel_handoffs_without_failure_or_recursive_portal) {
 using namespace appfake;
 for(bool duringFetch:{false,true}) {
  init();cancelFetch=duringFetch;cancelConnect=!duringFetch;connections={wifi::ConnectStatus::Connected};
  auto sleep=run();CHECK(!sleep.button);CHECK(sleep.seconds==0);CHECK(state.button.pending==button::Event::Long);
  CHECK(state.network.failures==0);CHECK(state.weather.failureCount==0);CHECK(state.offline.mode==offline::Mode::Normal);
  CHECK(portals==0);saved=true;run();CHECK(portals==1);CHECK(portalTimeout==600000);
 }
}
TEST(app_release_wake_preserves_absolute_deadline_without_work) {
 using namespace appfake;init();gpio=true;state.button.waitingForRelease=true;
 state.button.timerDeadlineUs=static_cast<int64_t>(now+23)*1000000;
 auto sleep=run();CHECK(sleep.seconds==23);CHECK(connects==0);CHECK(mounts==0);CHECK(clockDraws==0);
}
TEST(app_due_offline_probe_respects_api_rate_limit_without_wake_loop) {
 using namespace appfake;init();
 state.offline={offline::Mode::RetryPending,now};
 state.weather={static_cast<uint8_t>(weather::Failure::RateLimited),1,now+300,1};
 connections={wifi::ConnectStatus::Connected};
 auto sleep=run();CHECK(connects==1);CHECK(fetches==0);CHECK(sleep.seconds>0);
 CHECK(state.offline.mode==offline::Mode::Normal);
}
TEST(app_release_with_simultaneous_timer_runs_due_clock) {
 using namespace appfake;init();gpio=timerAlso=true;state.button.waitingForRelease=true;
 state.forceWeather=false;state.nextWeather=now+1000;
 auto sleep=run();CHECK(sleep.seconds>0);CHECK(clockDraws==1);CHECK(connects==0);
}
TEST(app_cancel_while_still_held_replays_long_once) {
 using namespace appfake;init();pressed=true;cancelFetch=true;connections={wifi::ConnectStatus::Connected};
 auto sleep=run();CHECK(sleep.seconds==0);CHECK(state.button.waitingForRelease);CHECK(state.button.pending==button::Event::Long);
 saved=true;run();CHECK(portals==1);CHECK(portalTimeout==600000);
}
TEST(app_portal_cancel_during_rate_limit_replaces_closed_portal) {
 using namespace appfake;init();input=button::Event::Long;portalExit=portal::Exit::Cancelled;
 state.weather={static_cast<uint8_t>(weather::Failure::RateLimited),1,now+3600,1};
 auto sleep=run();CHECK(sleep.seconds>0);CHECK(connects==0);CHECK(fetches==0);
 CHECK(pages.back()=="weather-failed");CHECK(!state.clockFrameReady);
}
TEST(app_light_sleep_only_for_2in9d_refreshes_with_radio_off) {
 using namespace appfake;
 // Minute partial with retained settings: no radio, hook armed.
 init();state.forceWeather=false;state.nextWeather=now+3600;auto sleep=run();CHECK(!sleep.button);CHECK(clockDraws==1);
 CHECK((epd::mockIdleAtRefresh==std::vector<bool>{true}));
 // Weather full refresh happens after wifi::stop(): hook armed.
 init();fetchOk=true;connections={wifi::ConnectStatus::Connected};sleep=run();CHECK(fetches==1);CHECK(pages.back()=="weather-clock");
 CHECK(!epd::mockIdleAtRefresh.empty()&&epd::mockIdleAtRefresh.back());CHECK(!radio);
 // Portal page is drawn with the AP running: original waits only.
 init();pressed=true;input=button::Event::Long;connections={wifi::ConnectStatus::Connected};run();CHECK(portals==1);CHECK(pages.front()=="portal");
 CHECK(!epd::mockIdleAtRefresh.empty()&&!epd::mockIdleAtRefresh.front());
 // WX29 never uses the 2.9D light-sleep waits.
 init();state.model=0;cfg.epdModel=0;state.forceWeather=false;state.nextWeather=now+3600;run();CHECK(clockDraws==1);
 CHECK((epd::mockIdleAtRefresh==std::vector<bool>{false}));
}

TEST(app_news_runs_once_only_after_successful_weather) {
 using namespace appfake;init();fetchOk=newsOk=true;connections={wifi::ConnectStatus::Connected};
 auto sleep=run();CHECK(newsRequests==1);CHECK(connects==1);CHECK(displayedMessage=="中新：今日综合要闻");
 CHECK(!radio);CHECK(state.weather.failureClass==0);CHECK(!sleep.button);
 // Repeated minute ticks, including maintenance refresh, do not mount FS or use RF.
 int initialMounts=mounts;
 for(int i=0;i<10;++i){now+=sleep.seconds;sleep=run();CHECK(newsRequests==1);CHECK(connects==1);CHECK(mounts==initialMounts);}
 // A short press forces an existing weather cycle, with one news request.
 input=button::Event::Short;gpio=true;connections={wifi::ConnectStatus::Connected};run();CHECK(newsRequests==2);CHECK(connects==2);
 init();fetchOk=false;connections={wifi::ConnectStatus::Connected};run();CHECK(newsRequests==0);
 init();connections={wifi::ConnectStatus::NetworkNotFound};run();CHECK(newsRequests==0);
}
TEST(app_news_failure_cached_headline_and_fallback_do_not_affect_weather) {
 using namespace appfake;init();fetchOk=true;connections={wifi::ConnectStatus::Connected};
 run();CHECK(newsRequests==1);CHECK(displayedMessage=="天气摘要");CHECK(state.weather.failureClass==0);CHECK(!radio);
 newsOk=true;input=button::Event::Short;gpio=true;connections={wifi::ConnectStatus::Connected};run();CHECK(displayedMessage=="中新：今日综合要闻");
 newsOk=false;input=button::Event::Short;connections={wifi::ConnectStatus::Connected};run();CHECK(displayedMessage=="中新：今日综合要闻");
 now+=86401;input=button::Event::Short;connections={wifi::ConnectStatus::Connected};run();CHECK(displayedMessage=="天气摘要");CHECK(state.weather.failureClass==0);
}
TEST(app_news_setup_success_and_cancel_keep_existing_handoff) {
 using namespace appfake;init();input=button::Event::Long;saved=newsOk=true;
 run();CHECK(portals==1);CHECK(connects==0);CHECK(newsRequests==1);CHECK(displayedMessage=="中新：今日综合要闻");
 CHECK(!radio);CHECK(epd::mockIdleAtRefresh.back());
 init();fetchOk=true;cancelNews=true;connections={wifi::ConnectStatus::Connected};
 auto sleep=run();CHECK(newsRequests==1);CHECK(sleep.seconds==0);CHECK(!radio);CHECK(state.button.pending==button::Event::Long);
 CHECK(pages.empty());
}
TEST(app_cold_boot_without_ntp_uses_weather_http_date) {
 using namespace appfake;init();valid=false;reset=power::Wake::PowerOn;ntpOk=false;fetchOk=true;
 const uint32_t date=now+7;serverTime=date;connections={wifi::ConnectStatus::Connected};
 auto sleep=run();CHECK(!sleep.button);CHECK(fetches==1);CHECK(state.timeValid);CHECK(state.lastNtpSync==date);
 CHECK(pages.back()=="weather-clock");CHECK(state.network.failures==0);CHECK(!state.forceWeather);
 CHECK(state.nextWeather==date+3600);
 // No Date header: an unknown clock is never shown or scheduled; network retry.
 init();valid=false;reset=power::Wake::PowerOn;ntpOk=false;fetchOk=true;connections={wifi::ConnectStatus::Connected};
 sleep=run();CHECK(!sleep.button);CHECK(fetches==1);CHECK(!state.timeValid);CHECK(pages.back()=="weather-failed");
 CHECK(state.network.failures==1);CHECK(sleep.seconds==60);
}
TEST(app_battery_icon_sampled_once_before_wifi_on_weather_wakes) {
 using namespace appfake;
 // One reading before the radio starts, bars drawn after the layout and remembered.
 init();fetchOk=true;connections={wifi::ConnectStatus::Connected};run();
 CHECK(supplySamples==1);CHECK(!radioAtSample);CHECK(pages.back()=="weather-clock");
 CHECK(icons.size()==1);CHECK(icons.back().bars==4);CHECK(icons.back().page=="weather-clock");
 CHECK(state.batteryShown==5);
 // Minute wakes never sample or redraw it (no ADC/time cost per minute).
 const int before=supplySamples;state.forceWeather=false;state.nextWeather=now+3600;
 for(int i=0;i<3;++i){now+=60;run();}CHECK(supplySamples==before);CHECK(icons.size()==1);
 // A boundary wobble within the hysteresis keeps 4 bars; a clear drop shows 3.
 init();state.batteryShown=5;supply={true,3875,false};fetchOk=true;connections={wifi::ConnectStatus::Connected};run();
 CHECK(icons.back().bars==4);CHECK(state.batteryShown==5);
 init();state.batteryShown=5;supply={true,3860,false};fetchOk=true;connections={wifi::ConnectStatus::Connected};run();
 CHECK(icons.back().bars==3);CHECK(state.batteryShown==4);
 // Weather-only layout gets the icon too.
 init();state.showTime=0;cfg.showTime=0;fetchOk=true;connections={wifi::ConnectStatus::Connected};run();
 CHECK(pages.back()=="weather-only");CHECK(icons.size()==1);CHECK(icons.back().page=="weather-only");
}
TEST(app_battery_icon_follows_voltage_and_hides_without_a_cell_reading) {
 using namespace appfake;
 // No USB sensing: a charger voltage just shows as bars.
 init();state.batteryShown=3;supply={true,4190,false};fetchOk=true;connections={wifi::ConnectStatus::Connected};run();
 CHECK(icons.size()==1);CHECK(icons.back().bars==5);CHECK(state.batteryShown==6);
 // A pin above the ADC range (e.g. open R15) clips; an ADC error or a voltage no
 // cell can have: the weather page is drawn without an icon, history kept.
 for(auto reading:{battery::Reading{false,0,true},battery::Reading{false,0,false},battery::Reading{false,1200,false},battery::Reading{false,5100,false}}){
  init();state.batteryShown=4;supply=reading;fetchOk=true;connections={wifi::ConnectStatus::Connected};run();
  CHECK(pages.back()=="weather-clock");CHECK(icons.empty());CHECK(state.batteryShown==4);
 }
 // Failed weather keeps the old picture: no icon redraw.
 init();fetchOk=false;connections={wifi::ConnectStatus::Connected};run();CHECK(icons.empty());
 // Portal save draws weather with the AP stopped; sampled once, after it.
 init();input=button::Event::Long;saved=true;run();CHECK(portals==1);CHECK(supplySamples==1);CHECK(!radioAtSample);CHECK(icons.size()==1);
}
TEST(app_cold_boot_checks_battery_divider_once_for_the_flasher) {
 using namespace appfake;
 // Power-on (also the boot after flashing): sampled before anything else,
 // reused by the weather cycle; never on deep-sleep minute wakes.
 init();valid=false;reset=power::Wake::PowerOn;fetchOk=true;connections={wifi::ConnectStatus::Connected};run();
 CHECK(supplySamples==1);CHECK(!radioAtSample);CHECK(icons.size()==1);
 init();state.forceWeather=false;state.nextWeather=now+3600;run();CHECK(supplySamples==0);
 // Without configuration (test-mode flashing) the check still runs before setup.
 init();valid=false;reset=power::Wake::PowerOn;haveConfig=false;run();CHECK(portals==1);CHECK(supplySamples==1);CHECK(icons.empty());
 CHECK(std::string(battery::verdict({true,3987,false}))=="ok");
 CHECK(std::string(battery::verdict({false,0,true}))=="clipped");
 CHECK(std::string(battery::verdict({false,5100,false}))=="range");
 CHECK(std::string(battery::verdict({false,0,false}))=="error");
}

TEST(app_short_press_cycles_to_calendar_without_radio) {
 using namespace appfake;init();
 cfg.pages={uint8_t(Page::Weather),uint8_t(Page::Calendar)};state.page=uint8_t(Page::Weather);state.forceWeather=false;
 state.lastNtpSync=now-3600;state.nextWeather=now+3600;gpio=true;input=button::Event::Short;
 auto sleep=run();
 CHECK(state.page==uint8_t(Page::Calendar));CHECK(pages.size()==1&&pages.back()=="calendar");
 CHECK(connects==0&&fetches==0);CHECK(state.showTime==0);CHECK(!sleep.button);
 CHECK(state.nextWeather>now);CHECK(icons.size()==1&&icons[0].page=="calendar");
 // Minute wakes on the calendar page draw no clock and do not touch the radio.
 gpio=false;now+=sleep.seconds;const int draws=clockDraws;sleep=run();
 CHECK(clockDraws==draws&&connects==0&&pages.size()==1);
 // Another press wraps around to the weather page and fetches it.
 gpio=true;input=button::Event::Short;connections={wifi::ConnectStatus::Connected};fetchOk=true;run();
 CHECK(state.page==uint8_t(Page::Weather));CHECK(fetches==1);CHECK(pages.back()=="weather-clock");CHECK(state.showTime==1);
}

TEST(app_calendar_syncs_time_once_a_day) {
 using namespace appfake;init();
 cfg.pages={uint8_t(Page::Calendar)};state.page=uint8_t(Page::Calendar);state.lastNtpSync=now-25*3600;
 connections={wifi::ConnectStatus::Connected};
 run();
 CHECK(connects==1&&fetches==0&&!radio);CHECK(pages.back()=="calendar");CHECK(state.lastNtpSync==now);
}

TEST(app_stock_list_fetches_all_codes_and_schedules_next_session) {
 using namespace appfake;init();
 cfg.pages={uint8_t(Page::StockList),uint8_t(Page::StockChart)};cfg.stocks={"sh000001","sz000001","sh600519"};
 state.page=uint8_t(Page::StockList);connections={wifi::ConnectStatus::Connected};
 run();
 CHECK(stockFetches==1&&stockSeries==3&&fetches==0&&!radio);CHECK(pages.back()=="stock-list-3");
 CHECK(state.nextWeather==stock::nextRefresh(now,false));CHECK(!state.forceWeather);
 // Short press: the chart page asks for the first code only.
 gpio=true;input=button::Event::Short;connections={wifi::ConnectStatus::Connected};run();
 CHECK(state.page==uint8_t(Page::StockChart));CHECK(stockFetches==2&&stockSeries==1);CHECK(pages.back()=="stock-chart");
}

TEST(app_press_onto_a_stock_page_redraws_its_kept_picture_at_once) {
 using namespace appfake;init();
 cfg.pages={uint8_t(Page::Weather),uint8_t(Page::StockChart)};cfg.stocks={"sh600519"};
 state.page=uint8_t(Page::StockChart);connections={wifi::ConnectStatus::Connected};
 run();
 CHECK(stockFetches==1&&pages.back()=="stock-chart");CHECK(keptSaves==1&&kept.count(uint8_t(Page::StockChart))==1);
 const uint32_t until=state.nextWeather;CHECK(kept[uint8_t(Page::StockChart)].until==until);
 // Weather -> stock chart before its next slot: no radio, the kept picture.
 state.page=uint8_t(Page::Weather);state.lastNtpSync=now;pages.clear();now+=600;
 gpio=true;input=button::Event::Short;
 auto sleep=run();
 CHECK(state.page==uint8_t(Page::StockChart));CHECK(connects==1&&stockFetches==1&&!radio);
 CHECK((pages==std::vector<std::string>{"stock-kept-2"}));CHECK(state.nextWeather==until&&!state.forceWeather);
 CHECK(!sleep.button);CHECK(icons.back().page=="stock-kept-2");
 // At its slot the quotes are downloaded again.
 state.page=uint8_t(Page::Weather);pages.clear();now=until;connections={wifi::ConnectStatus::Connected};
 gpio=true;input=button::Event::Short;run();
 CHECK(stockFetches==2&&pages.back()=="stock-chart");CHECK(keptSaves==2);
 // Other codes are another picture.
 state.page=uint8_t(Page::Weather);pages.clear();now+=60;cfg.stocks={"sz000001"};
 connections={wifi::ConnectStatus::Connected};gpio=true;input=button::Event::Short;run();
 CHECK(stockFetches==3&&pages.back()=="stock-chart");
 // A timer wake on the page (no press) always downloads.
 pages.clear();now+=60;state.forceWeather=true;gpio=false;input=button::Event::None;
 connections={wifi::ConnectStatus::Connected};run();
 CHECK(stockFetches==4&&pages.back()=="stock-chart");
}

TEST(app_stock_failure_keeps_picture_and_backs_off) {
 using namespace appfake;init();
 cfg.pages={uint8_t(Page::StockChart)};state.page=uint8_t(Page::StockChart);stockOk=false;
 connections={wifi::ConnectStatus::Connected};
 run();
 CHECK(stockFetches==1&&pages.empty());CHECK(state.weather.failureCount==1);
 CHECK(state.nextWeather==stock::nextRefresh(now,false));
 // Forced again a minute later, still inside the backoff: no radio.
 now+=60;state.forceWeather=true;run();
 CHECK(connects==1&&stockFetches==1);
}

TEST(app_removed_page_falls_back_to_first_enabled) {
 using namespace appfake;init();
 cfg.pages={uint8_t(Page::Calendar),uint8_t(Page::Weather)};state.page=uint8_t(Page::StockList);state.lastNtpSync=now;
 run();
 CHECK(state.page==uint8_t(Page::Calendar));CHECK(pages.back()=="calendar");CHECK(connects==0);
}

TEST(app_cold_boot_starts_at_first_configured_page) {
 using namespace appfake;init();valid=false;reset=power::Wake::PowerOn;
 cfg.pages={uint8_t(Page::Calendar),uint8_t(Page::Weather)};connections={wifi::ConnectStatus::Connected};
 run();
 CHECK(state.page==uint8_t(Page::Calendar));CHECK(pages.back()=="calendar");CHECK(fetches==0);
}

// ---------------------------------------------------------------- custom pages (kit/runtime.h)
struct CustomScope{CustomScope(){customfake::reset();}~CustomScope(){customfake::reset();}};
TEST(app_short_press_reaches_custom_page_without_radio) {
 using namespace appfake;CustomScope scope;init();customfake::count=1;customfake::nextRefresh=now+3600;
 state.page=uint8_t(Page::Weather);state.lastNtpSync=now;input=button::Event::Short;gpio=true;
 auto sleep=run();
 CHECK(state.page==kit::kCustomBase);CHECK((customfake::rendered==std::vector<uint8_t>{kit::kCustomBase}));
 CHECK(connects==0);CHECK(fetches==0);CHECK(stockFetches==0);CHECK(!radio);CHECK(!state.forceWeather);
 CHECK(state.nextWeather==now+3600);CHECK(state.showTime==0);CHECK(!sleep.button);CHECK(sleep.seconds==1800);
 CHECK(!icons.empty());
 now+=sleep.seconds;input=button::Event::Short;gpio=true;fetchOk=true;connections={wifi::ConnectStatus::Connected};
 run();CHECK(state.page==uint8_t(Page::Weather));CHECK(fetches==1);CHECK(customfake::rendered.size()==1);
}
TEST(app_custom_page_redraws_when_due_with_daily_time_sync) {
 using namespace appfake;CustomScope scope;init();customfake::count=1;
 state.page=kit::kCustomBase;state.showTime=0;state.forceWeather=false;state.nextWeather=now;state.lastNtpSync=now-25*3600;
 connections={wifi::ConnectStatus::Connected};
 run();CHECK(connects==1);CHECK(fetches==0);CHECK(stockFetches==0);CHECK(customfake::rendered.size()==1);CHECK(!radio);
}
TEST(app_setup_with_custom_pages_first_shows_one_after_saving) {
 using namespace appfake;CustomScope scope;init();customfake::count=2;customfake::placement=kit::Placement::Before;
 state.page=kPageCount;input=button::Event::Long;saved=true;
 run();
 CHECK(portals==1);CHECK(state.page==kit::kCustomBase);CHECK((customfake::rendered==std::vector<uint8_t>{kit::kCustomBase}));
 CHECK(stockFetches==0);CHECK(fetches==0);CHECK(!radio);
}
TEST(app_removed_or_faulted_custom_page_is_never_shown) {
 using namespace appfake;CustomScope scope;init();customfake::count=1;state.page=kit::kCustomBase+1;fetchOk=true;
 connections={wifi::ConnectStatus::Connected};
 run();CHECK(state.page==uint8_t(Page::Weather));CHECK(fetches==1);CHECK(customfake::rendered.empty());
 init();customfake::count=2;customfake::faulted=1;state.page=uint8_t(Page::Weather);state.lastNtpSync=now;
 input=button::Event::Short;gpio=true;
 run();CHECK(state.page==kit::kCustomBase+1);CHECK((customfake::rendered==std::vector<uint8_t>{uint8_t(kit::kCustomBase+1)}));
}
TEST(app_only_placement_hides_setup_pages_and_stock_never_runs_for_custom) {
 using namespace appfake;CustomScope scope;init();customfake::count=1;customfake::placement=kit::Placement::Only;
 cfg.pages={uint8_t(Page::StockChart)};state.page=uint8_t(Page::StockChart);state.lastNtpSync=now;
 run();CHECK(state.page==kit::kCustomBase);CHECK(stockFetches==0);CHECK(fetches==0);CHECK(customfake::rendered.size()==1);
}
TEST(app_weather_footer_replaces_headline_and_skips_its_request) {
 using namespace appfake;CustomScope scope;init();customfake::footer="周一例会 9:30";fetchOk=newsOk=true;
 connections={wifi::ConnectStatus::Connected};
 run();CHECK(displayedMessage=="周一例会 9:30");CHECK(newsRequests==0);
 init();customfake::footer="TOO-LONG";fetchOk=newsOk=true;connections={wifi::ConnectStatus::Connected};
 run();CHECK(newsRequests==1);CHECK(displayedMessage=="中新：今日综合要闻");
}

TEST(app_presses_during_an_update_each_move_one_page) {
 using namespace appfake;CustomScope scope;init();customfake::count=2;
 cfg.pages={uint8_t(Page::Weather),uint8_t(Page::Calendar)};state.page=uint8_t(Page::Weather);state.lastNtpSync=now;
 // Woken 1 ms after sleeping: one replayed press plus two counted during the
 // last refresh -> three pages on: weather, calendar, custom 0, [custom 1].
 state.button.pending=button::Event::Short;state.button.queued=2;
 run();
 CHECK(state.page==kit::kCustomBase+1);CHECK((customfake::rendered==std::vector<uint8_t>{uint8_t(kit::kCustomBase+1)}));
 CHECK(connects==0);CHECK(fetches==0);
 // One page only: a replayed press refreshes it, extra presses are not replayed.
 init();customfake::reset();state.button.pending=button::Event::Short;state.button.queued=3;fetchOk=true;
 connections={wifi::ConnectStatus::Connected};
 run();CHECK(state.page==uint8_t(Page::Weather));CHECK(fetches==1);CHECK(button::takeQueued()==0);
}

// ---------------------------------------------------------------- instant page switch
TEST(app_press_back_to_weather_redraws_the_last_forecast_at_once) {
 using namespace appfake;init();
 cfg.pages={uint8_t(Page::Weather),uint8_t(Page::Calendar)};state.page=uint8_t(Page::Calendar);state.showTime=0;
 state.lastNtpSync=now;state.forceWeather=false;state.nextWeather=now+7200;state.sleepMinutes=60;cfg.sleepMinutes=60;
 WeatherData w;w.date=cal::isoDate(cal::localDate(now));w.message="上次的天气";w.city="北京";
 snapshot::store(state.shown,w,now-600,1);
 gpio=true;input=button::Event::Short;
 auto sleep=run();
 CHECK(state.page==uint8_t(Page::Weather));CHECK(connects==0&&fetches==0);
 CHECK(pages.size()==1&&pages.back()=="weather-clock");CHECK(displayedMessage=="上次的天气");
 CHECK(state.nextWeather==now-600+3600);CHECK(!state.forceWeather);CHECK(!sleep.button);
 // An old download (past the interval) is fetched again before drawing.
 init();cfg.pages={uint8_t(Page::Weather),uint8_t(Page::Calendar)};state.page=uint8_t(Page::Calendar);state.lastNtpSync=now;
 snapshot::store(state.shown,w,now-4000,1);fetchOk=true;connections={wifi::ConnectStatus::Connected};
 gpio=true;input=button::Event::Short;run();
 CHECK(fetches==1&&state.page==uint8_t(Page::Weather));
 // With only the weather page a press still means "update now".
 init();snapshot::store(state.shown,w,now-60,1);fetchOk=true;connections={wifi::ConnectStatus::Connected};
 gpio=true;input=button::Event::Short;run();
 CHECK(fetches==1);
}
TEST(app_local_page_is_drawn_before_its_daily_time_sync) {
 using namespace appfake;init();
 cfg.pages={uint8_t(Page::Weather),uint8_t(Page::Calendar)};state.page=uint8_t(Page::Weather);
 state.lastNtpSync=now-25*3600;connections={wifi::ConnectStatus::Connected};
 gpio=true;input=button::Event::Short;
 run();
 CHECK(state.page==uint8_t(Page::Calendar));CHECK(connects==1);CHECK(wifi::pagesAtConnect==1);
 CHECK(pages.size()==1&&pages.back()=="calendar");CHECK(state.lastNtpSync==now);CHECK(!radio);
 // An untrusted clock (after a power cut) still syncs before drawing the date.
 init();cfg.pages={uint8_t(Page::Calendar)};state.page=uint8_t(Page::Calendar);state.timeValid=false;
 connections={wifi::ConnectStatus::Connected};
 run();CHECK(connects==1&&wifi::pagesAtConnect==0&&pages.back()=="calendar");
}

// ---------------------------------------------------------------- faults and low battery
TEST(app_low_battery_stops_before_the_radio_and_resumes_when_charged) {
 using namespace appfake;init();supply={true,3250,false};
 auto sleep=run();
 CHECK(connects==0&&fetches==0);CHECK((pages==std::vector<std::string>{"low-battery"}));
 CHECK(sleep.seconds==6*3600&&!sleep.button);CHECK(health::lowBattery());
 CHECK((faults==std::vector<health::Fault>{health::Fault::LowBattery}));CHECK(!state.clockFrameReady);
 // Later checks only read the voltage: no page, no radio, no second record.
 pages.clear();now+=6*3600;supply={true,3400,false};sleep=run();
 CHECK(pages.empty()&&connects==0&&sleep.seconds==6*3600&&faults.size()==1);
 // A press while it is still low changes nothing.
 gpio=true;input=button::Event::Short;sleep=run();
 CHECK(pages.empty()&&connects==0&&portals==0&&sleep.seconds==6*3600);
 // Above the resume voltage (on USB the divider reads the charger) it works again.
 gpio=false;input=button::Event::None;supply={true,3900,false};fetchOk=true;connections={wifi::ConnectStatus::Connected};
 run();CHECK(!health::lowBattery());CHECK(fetches==1);CHECK(pages.back()=="weather-clock");
}
TEST(app_the_press_that_ends_a_low_battery_stop_does_not_turn_the_page) {
 using namespace appfake;init();
 cfg.pages={uint8_t(Page::Weather),uint8_t(Page::Calendar)};state.page=uint8_t(Page::Weather);supply={true,3250,false};
 run();CHECK(pages.back()=="low-battery");
 pages.clear();supply={true,4100,false};gpio=true;input=button::Event::Short;fetchOk=true;connections={wifi::ConnectStatus::Connected};
 run();
 CHECK(!health::lowBattery());CHECK(state.page==uint8_t(Page::Weather));CHECK(fetches==1);CHECK(pages.back()=="weather-clock");
 // The next press is an ordinary one again.
 gpio=true;input=button::Event::Short;state.lastNtpSync=now;run();
 CHECK(state.page==uint8_t(Page::Calendar));CHECK(pages.back()=="calendar");
}
TEST(app_invalid_battery_reading_never_stops_the_device) {
 using namespace appfake;init();supply={false,0,true};fetchOk=true;connections={wifi::ConnectStatus::Connected};
 run();CHECK(fetches==1&&!health::lowBattery());CHECK(pages.back()=="weather-clock");CHECK(faults.empty());
}
TEST(app_brownout_reset_backs_off_and_a_second_one_stops_for_low_battery) {
 using namespace appfake;init();reset=power::Wake::Brownout;
 auto sleep=run();
 CHECK(connects==0&&pages.empty());CHECK(sleep.seconds==3600);CHECK((faults==std::vector<health::Fault>{health::Fault::Brownout}));
 // The retry browns out again: the cell cannot carry the radio.
 sleep=run();
 CHECK(connects==0);CHECK((pages==std::vector<std::string>{"low-battery"}));CHECK(sleep.seconds==6*3600);
 CHECK(health::lowBattery());CHECK(faults.size()==3&&faults.back()==health::Fault::LowBattery);
 // Charged: the next check resumes and a completed refresh forgets the brownouts.
 reset=power::Wake::DeepSleep;fetchOk=true;connections={wifi::ConnectStatus::Connected};
 run();CHECK(fetches==1&&!health::lowBattery());CHECK(health::noteBrownout()==1);
}
TEST(app_brownout_with_a_weak_reading_stops_at_once) {
 using namespace appfake;init();reset=power::Wake::Brownout;supply={true,3200,false};
 auto sleep=run();CHECK(connects==0);CHECK(pages.back()=="low-battery");CHECK(sleep.seconds==6*3600);
}
TEST(app_wake_watchdog_handoff_powers_the_panel_off_then_backs_off) {
 using namespace appfake;init();
 // What power.cpp's timer callback leaves behind before its one-second sleep.
 health::setPending(health::Fault::WakeTimeout);health::panelBusy(10);
 auto sleep=run();
 CHECK(sleep.seconds==3600);CHECK(connects==0&&pages.empty());
 CHECK(epd::mockPanelSleeps==1&&epd::mockResets==2);CHECK(!epd::mockClockFrame);
 CHECK((faults==std::vector<health::Fault>{health::Fault::WakeTimeout}));CHECK(state.forceWeather&&!state.clockFrameReady);
 uint8_t model=0;CHECK(!health::panelLeftActive(model));
 // The next wake is a normal one.
 now+=3600;fetchOk=true;connections={wifi::ConnectStatus::Connected};run();CHECK(fetches==1&&faults.size()==1);
}
TEST(app_crash_with_the_panel_active_powers_it_off_before_the_fault_sleep) {
 using namespace appfake;init();reset=power::Wake::Abnormal;resetWatchdog=true;health::panelBusy(10);
 auto sleep=run();
 CHECK(sleep.seconds==3600);CHECK(epd::mockPanelSleeps==1);CHECK((faults==std::vector<health::Fault>{health::Fault::Watchdog}));
 // Without a panel session in progress nothing is driven.
 init();reset=power::Wake::Abnormal;sleep=run();
 CHECK(sleep.seconds==3600&&epd::mockPanelSleeps==0);CHECK((faults==std::vector<health::Fault>{health::Fault::Panic}));
}
TEST(app_normal_wakes_leave_no_panel_session_open) {
 using namespace appfake;init();fetchOk=true;connections={wifi::ConnectStatus::Connected};
 run();uint8_t model=0;CHECK(!health::panelLeftActive(model));CHECK(epd::mockPanelSleeps==1);
 now+=60;state.forceWeather=false;state.nextWeather=now+3000;run();  // minute clock
 CHECK(!health::panelLeftActive(model));CHECK(faults.empty());
}
TEST(app_unmountable_resources_show_a_notice_once) {
 using namespace appfake;init();fsOk=false;
 auto sleep=run();
 CHECK(sleep.seconds==3600);CHECK((pages==std::vector<std::string>{"storage-fault"}));
 CHECK((faults==std::vector<health::Fault>{health::Fault::Filesystem}));
 now+=3600;sleep=run();CHECK(sleep.seconds==3600&&pages.size()==1&&faults.size()==1);
 // Mounting again clears the notice state.
 fsOk=true;fetchOk=true;connections={wifi::ConnectStatus::Connected};now+=3600;run();
 CHECK(!state.storageNoticeShown&&fetches==1);
}
