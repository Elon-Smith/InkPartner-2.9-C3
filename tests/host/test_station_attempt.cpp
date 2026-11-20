#include "check.h"
#include "net/station_attempt.h"
#include "net/wifi.h"
#include "esp_wifi.h"
#include "freertos/event_groups.h"
#include <algorithm>
#include <cstring>

namespace fake {
enum class Scenario { Missing, Success, FastSuccess, FastDhcp, Auth, Dhcp, ScanTimeout, ScanAbort, ScanReadError, DriverError, LostAfterScan };
struct Handler {esp_event_base_t base; int id; esp_event_handler_t fn; void* arg;};
struct Event {uint32_t at; int id; uint16_t detail;};
std::vector<Handler*> handlers;
std::vector<Event> queue;
Scenario scenario;
uint32_t now;
int scans, connects, modes, clears, stopScans, groups;
bool associated, connecting;
uint32_t cancelAt=UINT32_MAX;
wifi_config_t config;
void reset(Scenario next) {
 CHECK(handlers.empty()); CHECK(groups==0);
 scenario=next;now=0;scans=connects=modes=clears=stopScans=0;associated=connecting=false;queue.clear();config={};cancelAt=UINT32_MAX;
}
void post(uint32_t delay,int id,uint16_t detail=0) {queue.push_back({now+delay,id,detail});}
void dispatch(Event e) {
 wifi_event_sta_disconnected_t disconnect{e.detail}; wifi_event_sta_scan_done_t scan{e.detail};
 if(e.id==WIFI_EVENT_STA_CONNECTED) associated=true;
 if(e.id==WIFI_EVENT_STA_DISCONNECTED) {associated=false;connecting=false;}
 const auto base=e.id==IP_EVENT_STA_GOT_IP?IP_EVENT:WIFI_EVENT;
 for(const auto* h:handlers) if(h->base==base&&(h->id==-1||h->id==e.id))
  h->fn(h->arg,base,e.id,e.id==WIFI_EVENT_SCAN_DONE?static_cast<void*>(&scan):static_cast<void*>(&disconnect));
}
wifi::ConnectResult run(bool hint=false,bool portal=false) {
 WifiHint h{};if(hint) {h.magic=1;h.channel=1;h.bssid[0]=1;}
 bool started=portal;
 auto result=wifi::stationAttempt("saved","password",h,portal,started,10000,
   {[](void*){return now>=cancelAt;},nullptr});
 CHECK(now<=10000);CHECK(handlers.empty());CHECK(groups==0);
 if(portal)CHECK(modes==WIFI_MODE_APSTA);
 return result;
}
}
namespace wifi { bool hintValid(const WifiHint& h,const std::string&) {return h.magic!=0;} }
int64_t esp_timer_get_time() {return static_cast<int64_t>(fake::now)*1000;}
esp_err_t esp_event_handler_instance_register(esp_event_base_t base,int id,esp_event_handler_t fn,void* arg,esp_event_handler_instance_t* out) {
 auto h=new fake::Handler{base,id,fn,arg};fake::handlers.push_back(h);*out=h;return ESP_OK;
}
esp_err_t esp_event_handler_instance_unregister(esp_event_base_t,int,esp_event_handler_instance_t instance) {
 auto h=static_cast<fake::Handler*>(instance);std::erase(fake::handlers,h);delete h;return ESP_OK;
}
EventGroupHandle_t xEventGroupCreate(){++fake::groups;return new EventGroup;}
void vEventGroupDelete(EventGroupHandle_t e){--fake::groups;delete e;}
EventBits_t xEventGroupSetBits(EventGroupHandle_t e,EventBits_t bits){return e->bits|=bits;}
EventBits_t xEventGroupClearBits(EventGroupHandle_t e,EventBits_t bits){auto old=e->bits;e->bits&=~bits;return old;}
EventBits_t xEventGroupWaitBits(EventGroupHandle_t e,EventBits_t bits,bool clear,bool,uint32_t timeout) {
 auto deadline=fake::now+timeout;
 while(!(e->bits&bits)) {
  auto it=std::min_element(fake::queue.begin(),fake::queue.end(),[](auto a,auto b){return a.at<b.at;});
  if(it==fake::queue.end()||it->at>deadline){fake::now=deadline;break;}
  auto event=*it;fake::queue.erase(it);fake::now=event.at;fake::dispatch(event);
 }
 auto result=e->bits;if(clear)e->bits&=~bits;return result;
}
esp_err_t esp_wifi_disconnect(){
 if(!fake::associated&&!fake::connecting)return ESP_FAIL;
 std::erase_if(fake::queue,[](auto e){return e.id!=WIFI_EVENT_SCAN_DONE;});
 fake::post(1,WIFI_EVENT_STA_DISCONNECTED);return ESP_OK;
}
esp_err_t esp_wifi_set_mode(int mode){fake::modes=mode;return fake::scenario==fake::Scenario::DriverError?ESP_FAIL:ESP_OK;}
esp_err_t esp_wifi_set_config(int,const wifi_config_t* c){fake::config=*c;return ESP_OK;}
esp_err_t esp_wifi_start(){return ESP_OK;}
esp_err_t esp_wifi_connect(){
 using namespace fake;++connects;connecting=true;
 if(config.sta.channel==1 && scenario!=Scenario::FastSuccess && scenario!=Scenario::FastDhcp) {post(50,WIFI_EVENT_STA_DISCONNECTED,WIFI_REASON_NO_AP_FOUND);return ESP_OK;}
 if(scenario==Scenario::Auth)post(100,WIFI_EVENT_STA_DISCONNECTED,WIFI_REASON_AUTH_FAIL);
 else if(scenario==Scenario::LostAfterScan)post(100,WIFI_EVENT_STA_DISCONNECTED,WIFI_REASON_NO_AP_FOUND);
 else {post(100,WIFI_EVENT_STA_CONNECTED);if(scenario!=Scenario::Dhcp && scenario!=Scenario::FastDhcp)post(250,IP_EVENT_STA_GOT_IP);}
 return ESP_OK;
}
esp_err_t esp_wifi_scan_start(const wifi_scan_config_t* s,bool blocking){
 using namespace fake;++scans;CHECK(!blocking);CHECK(s->channel==0);CHECK(s->show_hidden);CHECK(std::strcmp(reinterpret_cast<char*>(s->ssid),"saved")==0);
 if(scenario!=Scenario::ScanTimeout) post(1600,WIFI_EVENT_SCAN_DONE,scenario==Scenario::ScanAbort?1:0);
 return ESP_OK;
}
esp_err_t esp_wifi_scan_stop(){++fake::stopScans;return ESP_OK;}
esp_err_t esp_wifi_clear_ap_list(){++fake::clears;return ESP_OK;}
esp_err_t esp_wifi_scan_get_ap_num(uint16_t* n){*n=fake::scenario==fake::Scenario::Missing?0:1;return fake::scenario==fake::Scenario::ScanReadError?ESP_FAIL:ESP_OK;}
esp_err_t esp_wifi_scan_get_ap_records(uint16_t* n,wifi_ap_record_t* ap){*n=1;ap->primary=11;ap->bssid[0]=9;return ESP_OK;}

TEST(station_complete_absence_and_channel_change) {
 using namespace fake;reset(Scenario::Missing);CHECK(run(true).status==wifi::ConnectStatus::NetworkNotFound);CHECK(scans==1);CHECK(connects==1);
 reset(Scenario::Success);CHECK(run(true,true).connected());CHECK(scans==1);CHECK(connects==2);CHECK(config.sta.channel==11);CHECK(config.sta.bssid[0]==9);
}
TEST(station_scan_timeout_abort_and_driver_error_never_mean_absence) {
 using namespace fake;
 for(auto scenario:{Scenario::ScanTimeout,Scenario::ScanAbort,Scenario::ScanReadError,Scenario::DriverError}) {
  reset(scenario);auto result=run();CHECK(result.status!=wifi::ConnectStatus::NetworkNotFound);CHECK(!result.connected());CHECK(connects==0);
  if(scenario==Scenario::ScanTimeout){CHECK(now==10000);CHECK(stopScans==1);CHECK(result.status==wifi::ConnectStatus::Timeout);}
 }
}
TEST(station_auth_and_dhcp_are_distinct) {
 using namespace fake;reset(Scenario::Auth);auto result=run();CHECK(result.status==wifi::ConnectStatus::AuthFailed);CHECK(result.reason==WIFI_REASON_AUTH_FAIL);
 reset(Scenario::Dhcp);result=run();CHECK(result.status==wifi::ConnectStatus::IpTimeout);CHECK(result.stage==wifi::ConnectStage::Dhcp);CHECK(now==10000);
 reset(Scenario::LostAfterScan);CHECK(run().status==wifi::ConnectStatus::Timeout);
}
TEST(station_cached_fast_path_skips_scan) {
 using namespace fake;reset(Scenario::FastSuccess);CHECK(run(true).connected());CHECK(scans==0);CHECK(connects==1);CHECK(now==250);
 reset(Scenario::FastDhcp);CHECK(run(true).status==wifi::ConnectStatus::IpTimeout);CHECK(scans==0);CHECK(connects==1);CHECK(now==10000);
}
TEST(station_cancel_scan_and_dhcp_without_counting_absence) {
 using namespace fake;
 reset(Scenario::ScanTimeout);cancelAt=125;
 CHECK(run().status==wifi::ConnectStatus::Cancelled);CHECK(now<=175);CHECK(stopScans==1);CHECK(connects==0);
 reset(Scenario::Dhcp);cancelAt=1850;
 CHECK(run().status==wifi::ConnectStatus::Cancelled);CHECK(now<=1900);CHECK(scans==1);
 reset(Scenario::FastDhcp);cancelAt=125;
 CHECK(run(true).status==wifi::ConnectStatus::Cancelled);CHECK(now<=175);CHECK(scans==0);
 reset(Scenario::Missing);cancelAt=0;
 CHECK(run().status==wifi::ConnectStatus::Cancelled);CHECK(scans==0);CHECK(connects==0);
}
