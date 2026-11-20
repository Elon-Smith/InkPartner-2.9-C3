#include "check.h"
#include "net/https.h"
#include "net/time_sync.h"
#include "esp_http_client.h"
#include "esp_crt_bundle.h"
#include "esp_netif_sntp.h"
#include "lwip/dns.h"
#include <algorithm>
#include <cstdio>
#include <map>
#include <string>
#include <vector>

struct Client {esp_http_client_config_t cfg;std::string url,host;bool stopped=false;int status=200;};
namespace netfake {
enum class Mode {Success,TlsWait,ReadWait,Stream,Oversize,Compressed,RateLimited,BadCert,Redirect,NotModified,HugeStream};
Mode mode=Mode::Success;
uint64_t now=0,cancelAt=UINT64_MAX,dnsDelay=10;
int clients=0,created=0,closed=0,shutdowns=0,dnsId=0,ntpStops=0;
bool queueFull=false;
struct Job {uint64_t at;dns_found_callback fn;void* arg;unsigned id;};
std::vector<Job> jobs;
std::map<int,Client*> sockets;
std::string lastUrl;
std::map<std::string,std::string> headers;
void dispatch(uint64_t target) {
 for(;;) {
  auto it=std::min_element(jobs.begin(),jobs.end(),[](auto a,auto b){return a.at<b.at;});
  if(it==jobs.end()||it->at>target)break;
  auto job=*it;jobs.erase(it);now=job.at;ip_addr_t address{job.id};job.fn(nullptr,&address,job.arg);
 }
 now=target;
}
bool cancelled(void*){return now>=cancelAt;}
operation::Cancel cancel(){return {cancelled,nullptr};}
void init(Mode next=Mode::Success) {
 CHECK(clients==0);dispatch(now+100000);CHECK(jobs.empty());sockets.clear();
 now=0;cancelAt=UINT64_MAX;dnsDelay=10;mode=next;created=closed=shutdowns=dnsId=ntpStops=0;queueFull=false;
 headers.clear();
}
HttpResponse run(){return httpsGet("d1.weather.com.cn","/weather_index/test.html",1000,cancel());}
void emit(Client* c,int kind,const std::string& data="",const char* key=nullptr,const char* value=nullptr) {
 esp_http_client_event_t e{kind,c->cfg.user_data,const_cast<char*>(data.data()),int(data.size()),key,value,c};
 c->cfg.event_handler(&e);
}
}
int64_t esp_timer_get_time(){return netfake::now*1000;}
void vTaskDelay(unsigned ms){netfake::dispatch(netfake::now+ms);}
int tcpip_try_callback(void(*fn)(void*),void* arg){if(netfake::queueFull)return ERR_MEM;fn(arg);return ERR_OK;}
int dns_gethostbyname_addrtype(const char*,ip_addr_t*,dns_found_callback cb,void* arg,int) {
 netfake::jobs.push_back({netfake::now+netfake::dnsDelay,cb,arg,unsigned(++netfake::dnsId)});return ERR_INPROGRESS;
}
char* ipaddr_ntoa_r(const ip_addr_t* ip,char* text,int n){std::snprintf(text,n,"198.51.100.%u",ip->id);return text;}
int esp_crt_bundle_attach(void*){return ESP_OK;}
Client* esp_http_client_init(const esp_http_client_config_t* cfg) {
 using namespace netfake;
 CHECK(cfg->is_async);CHECK(cfg->timeout_ms<=50);CHECK(cfg->crt_bundle_attach==esp_crt_bundle_attach);
 CHECK(cfg->disable_auto_redirect);CHECK(std::string(cfg->common_name)=="d1.weather.com.cn" || std::string(cfg->common_name)=="www.chinanews.com.cn");
 auto* c=new Client{*cfg,cfg->url,""};++clients;++created;lastUrl=c->url;sockets[created]=c;return c;
}
int esp_http_client_set_header(Client* c,const char* key,const char* val){if(std::string(key)=="Host")c->host=val;netfake::headers[key]=val;return ESP_OK;}
int esp_http_client_perform(Client* c) {
 using namespace netfake;CHECK(c->host=="d1.weather.com.cn" || c->host=="www.chinanews.com.cn");dispatch(now+40);
 if(mode==Mode::BadCert)return ESP_FAIL;
 if(mode==Mode::TlsWait)return ESP_ERR_HTTP_CONNECTING;
 if(mode==Mode::ReadWait)return ESP_ERR_HTTP_EAGAIN;
 if(c->host=="www.chinanews.com.cn") {
  emit(c,HTTP_EVENT_ON_HEADER,"","ETag","\"news\"");
  emit(c,HTTP_EVENT_ON_HEADER,"","Last-Modified","Sun, 15 Nov 2026 10:00:00 GMT");
 }
 if(mode==Mode::NotModified){c->status=304;return ESP_OK;}
 if(mode==Mode::Compressed)emit(c,HTTP_EVENT_ON_HEADER,"","Content-Encoding","gzip");
 if(mode==Mode::RateLimited){c->status=429;emit(c,HTTP_EVENT_ON_HEADER,"","Retry-After","120");}
 if(mode==Mode::Redirect){c->status=302;emit(c,HTTP_EVENT_ON_HEADER,"","Location",("http://www.weather.com.cn/other/weather_error_404.html?r="+std::string(300,'x')).c_str());}
 if(mode==Mode::HugeStream) {for(int i=0;i<40&&!c->stopped;++i)emit(c,HTTP_EVENT_ON_DATA,std::string(1024,'x'));}
 else if(mode==Mode::Oversize)emit(c,HTTP_EVENT_ON_DATA,std::string(16385,'a'));
 else if(mode==Mode::Stream) {
  for(int i=0;i<200&&!c->stopped;++i){dispatch(now+10);emit(c,HTTP_EVENT_ON_DATA,"part");}
 } else emit(c,HTTP_EVENT_ON_DATA,"weather");
 return c->stopped?ESP_FAIL:ESP_OK;
}
int esp_http_client_get_status_code(Client* c){return c->status;}
int esp_http_client_get_socket(Client* c){for(auto [fd,p]:netfake::sockets)if(p==c)return fd;return -1;}
int shutdown(int fd,int){netfake::sockets.at(fd)->stopped=true;++netfake::shutdowns;return 0;}
int esp_http_client_close(Client*){++netfake::closed;return ESP_OK;}
int esp_http_client_cleanup(Client* c){netfake::sockets.erase(esp_http_client_get_socket(c));delete c;--netfake::clients;return ESP_OK;}
int esp_netif_sntp_init(const esp_sntp_config_t*){return ESP_OK;}
int esp_netif_sntp_sync_wait(unsigned ms){vTaskDelay(ms);return ESP_FAIL;}
void esp_netif_sntp_deinit(){++netfake::ntpStops;}

TEST(https_cancel_dns_and_ignore_late_result) {
 using namespace netfake;init();dnsDelay=500;cancelAt=20;
 auto r=run();CHECK(r.cancelled);CHECK(now==20);CHECK(created==0);CHECK(jobs.size()==1);
 cancelAt=UINT64_MAX;dnsDelay=10;r=run();CHECK(r.transportOk);CHECK(lastUrl.find("198.51.100.2/")!=std::string::npos);
 dispatch(600);CHECK(jobs.empty());CHECK(clients==0);
}
TEST(https_cancel_tls_read_and_continuous_stream) {
 using namespace netfake;
 for(auto stage:{Mode::TlsWait,Mode::ReadWait,Mode::Stream}) {
  init(stage);cancelAt=125;auto r=run();CHECK(r.cancelled);CHECK(!r.transportOk);
  CHECK(now<=175);CHECK(clients==0);CHECK(closed==1);
  if(stage==Mode::Stream)CHECK(shutdowns==1);
 }
}
TEST(https_total_budget_size_encoding_and_certificate_validation) {
 using namespace netfake;init(Mode::TlsWait);auto r=run();CHECK(!r.transportOk);CHECK(!r.cancelled);CHECK(now<=1050);
 for(auto mode:{Mode::Oversize,Mode::Compressed,Mode::BadCert}) {
  init(mode);r=run();CHECK(!r.transportOk);CHECK(!r.cancelled);CHECK(clients==0);
 }
 init(Mode::Stream);r=run();CHECK(!r.transportOk);CHECK(now<=1050);CHECK(shutdowns==1);
 init(Mode::RateLimited);r=run();CHECK(r.transportOk);CHECK(r.status==429);CHECK(r.retryAfter==120);
 // Redirects are not followed; the Location header is kept (capped) for the caller.
 init(Mode::Redirect);r=run();CHECK(r.transportOk);CHECK(r.status==302);CHECK(r.location.size()==256);
 CHECK(r.location.rfind("http://www.weather.com.cn/other/weather_error_404.html",0)==0);
}
TEST(https_cancel_repeated_dns_and_queue_failure) {
 using namespace netfake;init();
 for(int i=0;i<100;++i){dnsDelay=500;cancelAt=now+10;CHECK(run().cancelled);}
 dispatch(now+1000);CHECK(jobs.empty());CHECK(created==0);CHECK(clients==0);
 cancelAt=UINT64_MAX;queueFull=true;CHECK(!run().transportOk);CHECK(jobs.empty());
}
TEST(ntp_cancel_and_timeout_release_service) {
 using namespace netfake;init();cancelAt=125;
 CHECK(timesync::syncNtp(3000,cancel())==operation::Result::Cancelled);CHECK(now==150);CHECK(ntpStops==1);
 init();CHECK(timesync::syncNtp(200,cancel())==operation::Result::Failed);CHECK(now==200);CHECK(ntpStops==1);
}

TEST(news_https_stream_completion_304_and_weather_limits_are_independent) {
 using namespace netfake;init(Mode::Stream);
 size_t bytes=0;
 auto done=[](void* p,const char*,size_t n){*static_cast<size_t*>(p)+=n;return HttpBodyAction::Complete;};
 HttpStream stream{done,&bytes,"\"old\"","Sun, 15 Nov 2026 09:00:00 GMT"};
 auto r=httpsNewsGet(4000,stream,cancel());
 CHECK(r.transportOk&&r.status==200);CHECK(r.body.empty());CHECK(bytes==4);CHECK(shutdowns==1);CHECK(clients==0);
 CHECK(headers["Host"]=="www.chinanews.com.cn");CHECK(headers["If-None-Match"]=="\"old\"");CHECK(headers.count("Referer")==0);
 CHECK(lastUrl.find("/rss/importnews.xml")!=std::string::npos);CHECK(r.etag=="\"news\"");CHECK(!r.lastModified.empty());
 init(Mode::NotModified);r=httpsNewsGet(4000,stream,cancel());CHECK(r.transportOk&&r.status==304&&r.body.empty());CHECK(shutdowns==0);
 init(Mode::Oversize);
 auto more=[](void*,const char*,size_t){return HttpBodyAction::Continue;};stream.consume=more;
 r=httpsNewsGet(4000,stream,cancel());CHECK(!r.transportOk);CHECK(shutdowns==0); // 16 KiB permitted but no complete item
 init(Mode::Oversize);r=run();CHECK(!r.transportOk);CHECK(shutdowns==1); // weather still capped at 16 KiB
 init(Mode::HugeStream);bytes=0;
 stream.consume=[](void* p,const char*,size_t n){*static_cast<size_t*>(p)+=n;return HttpBodyAction::Continue;};
 r=httpsNewsGet(4000,stream,cancel());CHECK(!r.transportOk);CHECK(bytes==32768);CHECK(shutdowns==1);CHECK(r.body.empty());
}
TEST(news_https_failure_cancellation_and_deadline_win_over_completion) {
 using namespace netfake;
 auto done=[](void*,const char*,size_t){return HttpBodyAction::Complete;};HttpStream stream{done};
 for(auto mode:{Mode::Compressed,Mode::BadCert,Mode::Redirect,Mode::RateLimited}) {
  init(mode);auto r=httpsNewsGet(4000,stream,cancel());CHECK(!r.transportOk);CHECK(clients==0);
 }
 init(Mode::Stream);cancelAt=55;auto r=httpsNewsGet(4000,stream,cancel());CHECK(r.cancelled&&!r.transportOk);CHECK(clients==0);
 init(Mode::TlsWait);r=httpsNewsGet(90000,stream,cancel());CHECK(!r.transportOk);CHECK(now<=4050);CHECK(closed==1);
 init(Mode::ReadWait);r=httpsNewsGet(4000,stream,cancel());CHECK(!r.transportOk);CHECK(now<=4050);CHECK(clients==0);
}
