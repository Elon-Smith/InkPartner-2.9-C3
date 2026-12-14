#include "check.h"
#include "portal/portal.h"
#include "portal/captive_dns.hpp"
#include "board/retained.h"
#include "net/time_sync.h"
#include "weather/weather.h"
#include "esp_http_server.h"
#include <algorithm>
#include <cstring>
#include <map>

extern const char index_html_start[] asm("_binary_index_html_start")="html";
extern const char index_html_end[] asm("_binary_index_html_end")="";
namespace portalfake {
enum class Mode {Timeout,CancelFirst,SaveFirst,CancelDuringSave,CancelScan,CancelConnect,CancelWeather};
Mode mode;
uint64_t now;
bool cancelled,connected,server;
int writes,completeCalls,phase,stops;
uint64_t cancelledAt;
uint64_t joinedAt;  // when a phone joins the hotspot (UINT64_MAX: never)
std::map<std::string,httpd_uri_t> routes;
RetainedState state;
std::string lastStatus;
bool query(void*){return cancelled;}
void request(const char* path,httpd_method_t method,const std::string& body="{}") {
 auto r=routes.at(std::string(path)+(method==HTTP_POST?" POST":" GET"));
 httpd_req_t req{r.user_ctx,path,method,body.size(),body};
 r.handler(&req);lastStatus=req.status;
}
void init(Mode next) {
 mode=next;now=0;cancelled=connected=server=false;writes=completeCalls=phase=stops=0;
 cancelledAt=0;joinedAt=UINT64_MAX;routes.clear();state={};state.timeValid=true;
}
void cancel(){cancelled=true;cancelledAt=now;}
void ready() {
 if(mode==Mode::CancelFirst){cancel();request("/api/v1/finish",HTTP_POST);CHECK(lastStatus=="410 Gone");}
 else if(mode==Mode::CancelScan)request("/api/v1/wifi/scan",HTTP_GET);
 else if(mode!=Mode::Timeout)request("/api/v1/wifi/connect",HTTP_POST);
}
void complete(const AppConfig&,const WeatherData&){++completeCalls;}
portal::Exit run(uint32_t timeout=20000) {
 AppConfig cfg;cfg.wifiSsid="original";cfg.locationId="101010100";
 auto result=portal::run(cfg,true,"/unused",timeout,complete,ready,{query,nullptr});
 CHECK(!server);CHECK(stops>0);
 return result;
}
}
int64_t esp_timer_get_time(){return portalfake::now*1000;}
void vTaskDelay(unsigned ms) {
 using namespace portalfake;now+=ms;
 if(ms!=50||cancelled)return;
 if((mode==Mode::SaveFirst||mode==Mode::CancelDuringSave||mode==Mode::CancelWeather)&&phase==0) {
  ++phase;request("/api/v1/location",HTTP_POST);
 } else if((mode==Mode::SaveFirst||mode==Mode::CancelDuringSave)&&phase==1) {
  ++phase;request("/api/v1/finish",HTTP_POST);CHECK(lastStatus=="200 OK");cancel();
  request("/api/v1/finish",HTTP_POST);CHECK(lastStatus=="200 OK"); // idempotent saved result
 }
}
int httpd_start(httpd_handle_t* s,const httpd_config_t*){*s=reinterpret_cast<void*>(1);portalfake::server=true;return ESP_OK;}
int httpd_stop(httpd_handle_t){portalfake::server=false;return ESP_OK;}
int httpd_register_uri_handler(httpd_handle_t,const httpd_uri_t* r){portalfake::routes[std::string(r->uri)+(r->method==HTTP_POST?" POST":" GET")]=*r;return ESP_OK;}
int httpd_register_err_handler(httpd_handle_t,int,esp_err_t(*)(httpd_req_t*,httpd_err_code_t)){return ESP_OK;}
int httpd_resp_set_status(httpd_req_t* r,const char* s){r->status=s;return ESP_OK;}
int httpd_resp_set_type(httpd_req_t*,const char*){return ESP_OK;}
int httpd_resp_set_hdr(httpd_req_t*,const char*,const char*){return ESP_OK;}
int httpd_resp_sendstr(httpd_req_t* r,const char* s){r->response=s;return ESP_OK;}
int httpd_resp_send(httpd_req_t*,const char*,int){return ESP_OK;}
int httpd_req_recv(httpd_req_t* r,char* out,size_t n){n=std::min(n,r->input.size()-r->read);memcpy(out,r->input.data()+r->read,n);r->read+=n;return int(n);}
int httpd_req_get_url_query_str(httpd_req_t*,char*,size_t){return ESP_FAIL;}
int httpd_query_key_value(const char*,const char*,char*,size_t){return ESP_FAIL;}
namespace retained {RetainedState& state(){return portalfake::state;}}
namespace timesync {
uint32_t now(){return 1700000000;}void set(uint32_t){}int64_t nowUs(){return 1700000000LL*1000000;}
operation::Result syncNtp(uint32_t,operation::Cancel){return operation::Result::Ok;}
}
namespace wifi {
bool startAccessPoint(){return true;}void stop(){++portalfake::stops;}
bool accessPointJoined(){return portalfake::now>=portalfake::joinedAt;}
bool stationReady(){return portalfake::connected;}
Failure lastFailure(){return Failure::Timeout;}
operation::Result scan(std::vector<Network>&,operation::Cancel c) {
 portalfake::cancel();CHECK(c.requested());return operation::Result::Cancelled;
}
ConnectResult connect(const std::string&,const std::string&,WifiHint&,operation::Cancel c) {
 if(portalfake::mode==portalfake::Mode::CancelConnect){portalfake::cancel();CHECK(c.requested());return {ConnectStatus::Cancelled};}
 portalfake::connected=true;return {ConnectStatus::Connected};
}
}
namespace weather {
std::string localDate(uint32_t){return "2026-11-10";}
Result fetch(const AppConfig&,uint32_t,uint32_t,operation::Cancel c) {
 Result r;
 if(portalfake::mode==portalfake::Mode::CancelWeather){portalfake::cancel();CHECK(c.requested());r.cancelled=true;return r;}
 r.ok=true;r.data.date="2026-11-10";r.location.id="101010100";return r;
}
operation::Result search(const std::string&,std::vector<Location>&,std::string&,uint32_t,operation::Cancel){return operation::Result::Failed;}
}
namespace portal {
esp_err_t CaptiveDns::Start(){return ESP_OK;}void CaptiveDns::Stop(){}
bool applyPatch(const std::string&,Draft&,std::string&){return true;}
bool canFinish(const Draft& d){return d.wifiReady&&d.weatherReady;}
bool commit(const char*,const Draft& d,AppConfig& c,std::string&){
 CHECK(canFinish(d));++portalfake::writes;
 if(portalfake::mode==portalfake::Mode::CancelDuringSave)portalfake::cancel();
 c=d.config;return true;
}
}
TEST(portal_cancel_before_save_blocks_commit) {
 using namespace portalfake;init(Mode::CancelFirst);CHECK(run()==portal::Exit::Cancelled);CHECK(writes==0);CHECK(completeCalls==0);
}
TEST(portal_completed_save_wins_over_later_exit) {
 using namespace portalfake;init(Mode::SaveFirst);CHECK(run()==portal::Exit::Saved);CHECK(writes==1);CHECK(completeCalls==1);
}
TEST(portal_exit_cannot_interrupt_atomic_commit_already_accepted_under_lock) {
 using namespace portalfake;init(Mode::CancelDuringSave);CHECK(run()==portal::Exit::Saved);CHECK(writes==1);CHECK(completeCalls==1);
}
TEST(portal_cancel_active_scan_connect_or_weather_discards_draft) {
 using namespace portalfake;
 for(auto stage:{Mode::CancelScan,Mode::CancelConnect,Mode::CancelWeather}) {
  init(stage);CHECK(run()==portal::Exit::Cancelled);CHECK(writes==0);CHECK(completeCalls==0);
  CHECK(now-cancelledAt<=50);
 }
}
TEST(portal_timeout_is_distinct_and_closes_services) {
 using namespace portalfake;init(Mode::Timeout);CHECK(run()==portal::Exit::Timeout);CHECK(writes==0);CHECK(now==20000);
}
TEST(portal_closes_early_when_no_phone_joins_the_hotspot) {
 using namespace portalfake;init(Mode::Timeout);
 CHECK(run(600000)==portal::Exit::Timeout);CHECK(writes==0);CHECK(now==portal::kJoinWindowMs);
}
TEST(portal_keeps_its_full_window_once_a_phone_has_joined) {
 using namespace portalfake;init(Mode::Timeout);joinedAt=100000;
 CHECK(run(600000)==portal::Exit::Timeout);CHECK(now==600000);
 // Joined in the last moment before the join deadline still counts.
 init(Mode::Timeout);joinedAt=portal::kJoinWindowMs-50;
 CHECK(run(600000)==portal::Exit::Timeout);CHECK(now==600000);
}
TEST(portal_join_limit_never_extends_a_shorter_window) {
 using namespace portalfake;init(Mode::Timeout);CHECK(run(120000)==portal::Exit::Timeout);CHECK(now==120000);
}
