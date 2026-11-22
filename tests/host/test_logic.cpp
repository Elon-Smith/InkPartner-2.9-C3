// Configuration migration, weather parser, transactional setup and retries.
#include <cstdio>
#include <filesystem>
#include "portal/dns_packet.h"
#include <string>

#include "check.h"
#include "board/battery_level.h"
#include "config/app_config.h"
#include "config/validate.h"
#include "net/http_date.h"
#include "portal/portal.h"
#include "weather/backoff.h"
#include "weather/weather_parse.h"

namespace {

const std::string kConfigV3 =
    R"({"config_version":3,"city":"北京","epd_type":"epd2in9d","epd_type_index":10,"showtime":1,)"
    R"("sleeptime":60,"start_time":6,"end_time":23,"update_time":"2","wifi_ssid":"home",)"
    R"("wifi_password":"secret123","contrast":0,"qweather_host":"abc123xyz.re.qweatherapi.com",)"
    R"("qweather_api_key":"0123456789abcdef0123","qweather_location_id":"101010100",)"
    R"("qweather_location_name":"北京","qweather_air_coordinates":"39.90/116.40"})";

std::string replace(std::string s, const std::string& from, const std::string& to) {
  const size_t at = s.find(from);
  if (at != std::string::npos) s.replace(at, from.size(), to);
  return s;
}

bool parse(const std::string& json, AppConfig& c) { return config::parse(json.data(), json.size(), c); }

void writeFile(const std::string& file, const std::string& text) {
  FILE* f = fopen(file.c_str(), "wb");
  fwrite(text.data(), 1, text.size(), f);
  fclose(f);
}

}  // namespace


TEST(config_migrates_v1_v2_v3_without_credentials) {
  for (int version : {1,2,3}) {
    AppConfig c;
    CHECK(parse(replace(kConfigV3,"\"config_version\":3", "\"config_version\":"+std::to_string(version)), c));
    CHECK(c.wifiSsid == "home" && c.wifiPassword == "secret123");
    CHECK(c.locationId == "101010100" && c.legacyLocation && !c.locationAuto);
    CHECK(c.epdModel == 10 && c.showTime == 1 && c.sleepMinutes == 60 && c.startHour == 6 && c.endHour == 23);
    const auto serialized = config::serialize(c);
    CHECK(serialized.find("qweather") == std::string::npos);
    CHECK(serialized.find("0123456789abcdef0123") == std::string::npos);
    AppConfig again;
    CHECK(parse(serialized, again) && !again.legacyLocation && again.weatherReady());
    CHECK(config::serialize(again) == serialized);
  }
  AppConfig c;
  CHECK(parse(replace(kConfigV3,"\"qweather_location_id\":\"101010100\"","\"qweather_location_id\":\"\""),c));
  CHECK(c.locationId.empty() && c.legacyLocation && c.city == "北京" && !c.locationAuto);
}
TEST(config_rejects_invalid_but_preserves_compatible_settings) {
  AppConfig c;
  CHECK(parse(replace(kConfigV3,"epd2in9d","wx29"),c) && c.epdModel == 0);
  CHECK(!parse(replace(kConfigV3,"epd2in9d","wf29"),c));
  CHECK(!parse(replace(kConfigV3,"secret123","short"),c));
  CHECK(parse(replace(kConfigV3,"secret123",""),c));
  CHECK(!parse(replace(kConfigV3,"\"sleeptime\":60","\"sleeptime\":45"),c));
  CHECK(parse(replace(kConfigV3,"\"sleeptime\":60","\"sleeptime\":90"),c) && c.sleepMinutes == 90);
  CHECK(!parse(replace(kConfigV3,"\"end_time\":23","\"end_time\":6"),c));
  CHECK(!parse("{broken",c));
  CHECK(parse(kConfigV3,c));
  CHECK(!parse(replace(config::serialize(c),"\"location_id\":\"101010100\"","\"location_id\":\"123\""),c));
}
TEST(config_backup_and_failed_commit_preserve_previous) {
  const std::string dir = check::path("build/host-tests/storage");
  std::filesystem::create_directories(dir);
  AppConfig c, loaded;
  CHECK(parse(kConfigV3,c)); CHECK(config::save(dir.c_str(),c));
  CHECK(config::load(dir.c_str(),loaded) && loaded.wifiSsid == "home");
  writeFile(dir+"/config.bak", config::serialize(c)); writeFile(dir+"/config.json", "broken");
  CHECK(config::load(dir.c_str(),loaded) && loaded.wifiPassword == "secret123");
  portal::Draft draft; draft.config = c; draft.wifiReady = draft.weatherReady = true;
  draft.config.wifiSsid = "new-network";
  std::string error;
  CHECK(!portal::commit((dir+"/missing/dir").c_str(),draft,loaded,error));
  CHECK(loaded.wifiSsid == "home");
  CHECK(config::load(dir.c_str(),loaded) && loaded.wifiSsid == "home");
  CHECK(portal::commit(dir.c_str(),draft,loaded,error) && loaded.wifiSsid == "new-network");
}
TEST(portal_validation_and_transaction) {
  portal::Draft draft; CHECK(parse(kConfigV3,draft.config));
  draft.savedConfig = draft.config;
  draft.wifiReady = draft.weatherReady = true;
  std::string error;
  CHECK(portal::applyPatch(R"({"wifi_ssid":"home","password":"","screen":"wx29","interval_minutes":90})",draft,error));
  CHECK(draft.config.wifiPassword == "secret123" && draft.config.epdModel == 0 && draft.config.sleepMinutes == 90);
  CHECK(portal::canFinish(draft));
  CHECK(!portal::applyPatch(R"({"wifi_ssid":"changed","invalidate_network":"bad"})",draft,error));
  CHECK(portal::canFinish(draft) && draft.config.wifiSsid == "home");
  const auto before = config::serialize(draft.config);
  CHECK(!portal::applyPatch(R"({"wifi_ssid":"other","password":"short"})",draft,error));
  CHECK(config::serialize(draft.config) == before && portal::canFinish(draft));
  CHECK(!portal::applyPatch(R"({"start":23,"end":6})",draft,error));
  CHECK(!portal::applyPatch(R"({"showtime":1,"showtime":0})",draft,error));
  CHECK(!portal::applyPatch(R"({"qweather_api_key":"obsolete"})",draft,error));
  CHECK(!portal::applyPatch(R"({"password":"secret\u0000extra"})",draft,error));
  CHECK(portal::applyPatch(R"({"invalidate_network":true})",draft,error));
  CHECK(!draft.wifiReady && !draft.weatherReady && !portal::canFinish(draft));
  CHECK(portal::applyPatch(R"({"wifi_ssid":"other","password":"newsecret"})",draft,error));
  CHECK(draft.config.wifiPassword == "newsecret");
  CHECK(portal::applyPatch(R"({"wifi_ssid":"other","password":"","open_network":true})",draft,error));
  CHECK(draft.config.wifiPassword.empty());
  CHECK(portal::applyPatch(R"({"wifi_ssid":"home","password":""})",draft,error));
  CHECK(draft.config.wifiPassword == "secret123");
  draft.wifiReady = draft.weatherReady = true;
  CHECK(portal::applyPatch(R"({"location_auto":true})",draft,error));
  CHECK(draft.config.locationAuto && draft.config.locationId.empty() && draft.wifiReady && !draft.weatherReady);
  CHECK(portal::applyPatch(R"({"location_auto":false,"location_id":"101280601","location_name":"深圳"})",draft,error));
  CHECK(!draft.config.locationAuto && draft.config.locationId == "101280601" && !draft.config.legacyLocation);
  AppConfig target = draft.config;
  CHECK(!portal::commit(check::path("build/host-tests").c_str(),draft,target,error));
}
TEST(portal_empty_password_does_not_imply_open_network) {
  portal::Draft draft;
  std::string error;
  CHECK(portal::applyPatch(R"({"wifi_ssid":"secured","open_network":false})",draft,error));
  CHECK(!draft.openNetwork && draft.config.wifiPassword.empty());
  draft.wifiReady = draft.weatherReady = true;
  CHECK(portal::applyPatch(R"({"wifi_ssid":"secured","open_network":true})",draft,error));
  CHECK(draft.openNetwork && !draft.wifiReady && !draft.weatherReady);
  CHECK(!portal::applyPatch(R"({"open_network":false,"start":99})",draft,error));
  CHECK(draft.openNetwork);
}
TEST(location_search_filters_scenic_and_deduplicates) {
  weather::Location place;
  CHECK(weather::parseLocation(R"(var ip="1.2.3.4";var id="101010300";var addr="北京,北京,朝阳区";)",place));
  CHECK(place.id == "101010300" && place.name == "北京 朝阳区");
  CHECK(!weather::parseLocation(R"(var id="999999999";var addr="未知";)",place));
  std::vector<weather::Location> results;
  CHECK(weather::parseSearch(R"(cb([{"ref":"101010300~beijing~朝阳~Chaoyang~朝阳~Chaoyang~10~100016~CY~北京"},{"ref":"101071201~liaoning~朝阳~Chaoyang~朝阳~Chaoyang~10~122000~CY~辽宁"},{"ref":"101010300~beijing~朝阳~Chaoyang~朝阳~Chaoyang~10~100016~CY~北京"},{"ref":"10101030006A~beijing~朝阳公园~Park~朝阳~Chaoyang~10~100016~CY~北京"}]))",results));
  CHECK(results.size() == 2 && results[0].name == "朝阳 · 北京" && results[1].name == "朝阳 · 辽宁");
  CHECK(weather::parseSearch("cb([])",results) && results.empty());
}
const std::string kWeather = R"(var dataSK={"cityname":"北京","temp":"-1.6","SD":"80%","sd":"unrelated","weathercode":"d07","aqi":"63"};var fc={"f":[{"fi":"12/31","fc":"6","fd":"-4","fa":"00","fb":"01"},{"fi":"01/01","fc":"5","fd":"-5","fa":"07","fb":"02"},{"fi":"01/02","fc":"5","fd":"-3","fa":"00","fb":"00"}]};)";
TEST(weather_fields_and_cross_year_dates) {
  WeatherData data;
  CHECK(weather::parseWeather(kWeather,"2026-12-31",data));
  CHECK(data.nowTemp == "-2" && data.nowHumidity == "80" && data.nowIcon == weather::mapIcon(305));
  CHECK(data.today.textDay == "晴" && data.tomorrow.textDay == "小雨" && data.tomorrow.tempMin == "-5");
  CHECK(data.airQuality == "良" && data.aqi == "63" && data.message == "今日晴，-4~6℃");
  CHECK(weather::parseWeather(kWeather,"2027-01-01",data));
  CHECK(data.today.textDay == "小雨" && data.tomorrow.textDay == "晴");
  CHECK(!weather::parseWeather(kWeather,"2027-01-03",data));
  CHECK(!weather::parseWeather(kWeather,"2026-02-30",data));
  CHECK(!weather::parseWeather(replace(kWeather,"12/31","02/30"),"2026-12-31",data));
  CHECK(!weather::parseWeather(replace(kWeather,"01/01","12/31"),"2026-12-31",data));
}
TEST(weather_missing_and_malformed_data_never_invent_values) {
  WeatherData data; CHECK(weather::parseWeather(kWeather,"2026-12-31",data)); const auto old = data.nowTemp;
  CHECK(!weather::parseWeather(replace(kWeather,"-1.6","NaN"),"2026-12-31",data) && data.nowTemp == old);
  CHECK(!weather::parseWeather(replace(kWeather,"80%",""),"2026-12-31",data));
  CHECK(weather::parseWeather(replace(kWeather,"\"aqi\":\"63\"","\"aqi\":\"\""),"2026-12-31",data));
  CHECK(data.airQuality == "--" && data.aqi.empty());
  CHECK(weather::parseWeather(replace(kWeather,"\"fc\":\"6\"","\"fc\":\"\""),"2026-12-31",data));
  CHECK(data.today.tempMax == "--");
  CHECK(weather::parseWeather(replace(kWeather,"d07","d99"),"2026-12-31",data));
  CHECK(data.nowText == "暂无");
  CHECK(!weather::parseWeather(std::string(16385,'x'),"2026-12-31",data));
}
TEST(captive_dns_valid_and_malformed_packets) {
  std::vector<unsigned char> q = {1,2,1,0,0,1,0,0,0,0,0,0,3,'a','b','c',0,0,1,0,1};
  unsigned char out[300]{};
  CHECK(portal::BuildDnsAnswer(q.data(),q.size(),out,sizeof(out)) == q.size()+16);
  CHECK(out[7] == 1 && out[q.size()+12] == 192 && out[q.size()+15] == 1);
  q[18]=28; CHECK(portal::BuildDnsAnswer(q.data(),q.size(),out,sizeof(out)) == q.size() && out[7] == 0);
  q[12]=0xc0; CHECK(portal::BuildDnsAnswer(q.data(),q.size(),out,sizeof(out)) == 0);
  q[12]=3; CHECK(portal::BuildDnsAnswer(q.data(),q.size()-1,out,sizeof(out)) == 0);
  q[18]=1; CHECK(portal::BuildDnsAnswer(q.data(),q.size(),out,20) == 0);
}
TEST(captive_dns_answers_edns_queries_without_opt) {
  // ARCOUNT=1 with an EDNS0 OPT record, as sent by Android's default resolver.
  std::vector<unsigned char> q = {1,2,1,0,0,1,0,0,0,0,0,1,3,'a','b','c',0,0,1,0,1};
  const size_t question = q.size();
  q.insert(q.end(), {0,0,41,0x04,0xd0,0,0,0,0,0,0});
  unsigned char out[300]{};
  CHECK(portal::BuildDnsAnswer(q.data(),q.size(),out,sizeof(out)) == question+16);
  CHECK(out[7] == 1 && out[11] == 0 && out[question+12] == 192 && out[question+15] == 1);
  q[7]=1; CHECK(portal::BuildDnsAnswer(q.data(),q.size(),out,sizeof(out)) == 0);  // ANCOUNT != 0
  q[7]=0; q[9]=1; CHECK(portal::BuildDnsAnswer(q.data(),q.size(),out,sizeof(out)) == 0);  // NSCOUNT != 0
}
TEST(weather_helpers) {
  std::string lunar;
  CHECK(weather::lunarDate("2026-10-02", lunar) && lunar == "丙午马年八月廿二");
  CHECK(weather::lunarDate("2020-01-25", lunar) && lunar == "庚子鼠年正月初一");
  CHECK(weather::lunarDate("2023-03-22", lunar) && lunar == "癸卯兔年闰二月初一");
  CHECK(!weather::lunarDate("2019-12-31", lunar));
  CHECK(weather::weekday("2026-10-04") == "周日");
  CHECK(weather::mapIcon(100) == 0 && weather::mapIcon(999) == 50);
  CHECK(weather::isShortMessage("一般人群可正常活动。"));
  CHECK(!weather::isShortMessage("一二三四五六七八九十一二三四五六七八九十一二三四五"));
  uint32_t t = 0;
  CHECK(parseHttpDate("Fri, 02 Oct 2026 04:34:00 GMT", t) && t == 1790915640u);
  CHECK(!parseHttpDate("Fri, 02 Oct 2026 04:34:00 UTC", t));
}

TEST(backoff_policies) {
  using weather::Failure;
  WeatherBackoff q;
  const uint32_t now = 1790915640u;
  backoff::recordWeather(q, Failure::Transient, 0, 7, 60, now);
  CHECK(q.failureCount == 1 && q.retryNotBefore == now + 3600);
  CHECK(backoff::weatherBlocked(q, 7, true, now + 10));
  CHECK(!backoff::weatherBlocked(q, 7, true, now + 3600));
  CHECK(!backoff::weatherBlocked(q, 7, false, now));
  backoff::recordWeather(q, Failure::RateLimited, 90000, 7, 60, now);
  CHECK(q.failureCount == 2 && q.retryNotBefore == now + 86400);
  backoff::recordWeather(q, Failure::Configuration, 0, 7, 60, now);
  CHECK(q.failureCount == 1 && q.retryNotBefore == UINT32_MAX && backoff::weatherBlocked(q, 7, false, now));
  CHECK(!backoff::weatherBlocked(q, 8, true, now) && q.failureCount == 0);  // new host/key/city
  backoff::recordWeather(q, Failure::None, 0, 7, 60, now);
  CHECK(q.failureCount == 0);

  NetworkRetry r;
  for (uint32_t expected : {60u, 120u, 600u, 3600u, 3600u}) {
    backoff::recordNetworkFailure(r, true, now);
    CHECK(r.dueUnix == now + expected);
  }
}

// Bars: 0% at the InkScreen42 V1.5 DC-DC minimum (3000 mV), 20% per bar on
// its open-circuit curve, 20 mV hysteresis against the bars shown last time.
TEST(battery_bars_follow_dcdc_floor_and_hysteresis) {
  using battery::bars;
  const int fresh[][2] = {{2600, 0}, {3000, 0}, {3001, 1}, {3741, 1}, {3742, 2}, {3793, 2}, {3794, 3},
                          {3884, 3}, {3885, 4}, {4008, 4}, {4009, 5}, {4200, 5}};
  for (const auto& c : fresh) CHECK(bars(static_cast<uint16_t>(c[0]), 0) == c[1]);
  // `shown` is bars + 1. Within 20 mV of a floor the previous bars stay.
  CHECK(bars(3870, 5) == 4);
  CHECK(bars(3864, 5) == 3);
  CHECK(bars(3900, 4) == 3);
  CHECK(bars(3905, 4) == 4);
  CHECK(bars(3010, 1) == 0);
  CHECK(bars(4150, 1) == 5);  // after charging the jump is immediate
  CHECK(bars(3500, 6) == 1);  // 5 bars shown, deep drop
  CHECK(bars(3900, 99) == 4); // corrupt history: plain table
  CHECK(battery::plausible(2500) && battery::plausible(4500));
  CHECK(!battery::plausible(2499) && !battery::plausible(4501) && !battery::plausible(-1));
}
