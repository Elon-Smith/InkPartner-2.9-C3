#include "weather/weather_parse.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <memory>
#include "cJSON.h"
#include "config/validate.h"
namespace weather {
namespace {
struct Delete { void operator()(cJSON* p) const { cJSON_Delete(p); } };
using Json = std::unique_ptr<cJSON, Delete>;
std::string field(const cJSON* root, const char* key) {
  const cJSON* p = cJSON_GetObjectItemCaseSensitive(root, key);
  return cJSON_IsString(p) && p->valuestring ? p->valuestring : "";
}
struct Condition { const char* code; const char* text; uint16_t icon; };
constexpr Condition kConditions[] = {
    {"00", "晴", 100}, {"01", "多云", 101}, {"02", "阴", 104}, {"03", "阵雨", 300}, {"04", "雷阵雨", 302},
    {"05", "雷阵雨伴有冰雹", 304}, {"06", "雨夹雪", 404}, {"07", "小雨", 305}, {"08", "中雨", 306},
    {"09", "大雨", 307}, {"10", "暴雨", 310}, {"11", "大暴雨", 311}, {"12", "特大暴雨", 312},
    {"13", "阵雪", 407}, {"14", "小雪", 400}, {"15", "中雪", 401}, {"16", "大雪", 402}, {"17", "暴雪", 403},
    {"18", "雾", 501}, {"19", "冻雨", 313}, {"20", "沙尘暴", 507}, {"21", "小到中雨", 314},
    {"22", "中到大雨", 315}, {"23", "大到暴雨", 316}, {"24", "暴雨到大暴雨", 317},
    {"25", "大暴雨到特大暴雨", 318}, {"26", "小到中雪", 408}, {"27", "中到大雪", 409},
    {"28", "大到暴雪", 410}, {"29", "浮尘", 504}, {"30", "扬沙", 503}, {"31", "强沙尘暴", 508},
    {"32", "浓雾", 509}, {"49", "强浓雾", 510}, {"53", "霾", 502}, {"54", "中度霾", 511},
    {"55", "重度霾", 512}, {"56", "严重霾", 513}, {"57", "大雾", 514}, {"58", "特强浓雾", 515},
    {"99", "暂无", 999}, {"301", "雨", 399}, {"302", "雪", 499},
};

const Condition* FindCondition(std::string code) {
    if (!code.empty() && (code.front() == 'd' || code.front() == 'n')) code.erase(0, 1);
    if (code.size() == 1) code.insert(0, "0");
    for (const auto& item : kConditions) if (code == item.code) return &item;
    return nullptr;
}


std::string object(const std::string& body, const std::string& name) {
  size_t p = body.find("var " + name);
  if (p == std::string::npos) return {};
  p += 4 + name.size();
  while (p < body.size() && body[p] == ' ') ++p;
  if (p == body.size() || body[p++] != '=') return {};
  while (p < body.size() && body[p] == ' ') ++p;
  if (p == body.size() || body[p] != '{') return {};
  const size_t start = p;
  int depth = 0;
  bool quoted = false;
  for (; p < body.size(); ++p) {
    const char ch = body[p];
    if (quoted) {
      if (ch == '\\') ++p;
      else if (ch == '"') quoted = false;
    } else if (ch == '"') quoted = true;
    else if (ch == '{') { if (++depth > 32) return {}; }
    else if (ch == '}' && --depth == 0) return body.substr(start, p - start + 1);
  }
  return {};
}
std::string jsString(const std::string& body, const std::string& name) {
  size_t p = body.find("var " + name + "=\"");
  if (p == std::string::npos) return {};
  p += name.size() + 6;
  const size_t end = body.find('"', p);
  return end == std::string::npos ? "" : body.substr(p, end - p);
}
std::vector<std::string> split(const std::string& s, char delimiter) {
  std::vector<std::string> result;
  size_t start = 0;
  for (;;) {
    const auto end = s.find(delimiter, start);
    result.push_back(s.substr(start, end == std::string::npos ? end : end - start));
    if (end == std::string::npos) return result;
    start = end + 1;
  }
}
bool validDate(const std::string& date) {
  std::string ignored;
  return date.size() == 10 && lunarDate(date, ignored);
}
std::string nextDate(const std::string& date) {
  int y = 0, m = 0, d = 0;
  if (!validDate(date) || sscanf(date.c_str(), "%d-%d-%d", &y, &m, &d) != 3) return {};
  const int days[] = {31,28,31,30,31,30,31,31,30,31,30,31};
  const bool leap = y % 4 == 0 && (y % 100 != 0 || y % 400 == 0);
  if (++d > days[m - 1] + (m == 2 && leap)) { d = 1; if (++m == 13) { m = 1; ++y; } }
  char buffer[20]; snprintf(buffer, sizeof(buffer), "%04d-%02d-%02d", y, m, d);
  return buffer;
}
std::string forecastDate(const std::string& input, const std::string& today) {
  int m = 0, d = 0; char extra = 0;
  if (sscanf(input.c_str(), "%d/%d%c", &m, &d, &extra) != 2) return {};
  int year = atoi(today.substr(0,4).c_str()), currentMonth = atoi(today.substr(5,2).c_str());
  if (m < currentMonth - 6) ++year;
  if (m > currentMonth + 6) --year;
  char buffer[20]; snprintf(buffer, sizeof(buffer), "%04d-%02d-%02d", year, m, d);
  return validDate(buffer) ? buffer : "";
}
bool temperature(const std::string& text, std::string& out) {
  if (!validate::numberText(text.c_str(), -100, 100)) return false;
  out = std::to_string(static_cast<int>(std::lround(strtof(text.c_str(), nullptr))));
  return true;
}
} // namespace

bool validAreaId(const std::string& id) {
  return id.size() == 9 && id.rfind("101", 0) == 0 &&
    std::all_of(id.begin(), id.end(), [](char c) { return c >= '0' && c <= '9'; });
}
bool parseLocation(const std::string& body, Location& out) {
  const auto id = jsString(body, "id");
  if (!validAreaId(id)) return false;
  std::string name, previous;
  for (const auto& part : split(jsString(body, "addr"), ',')) {
    if (part.empty() || part == previous) continue;
    if (!name.empty()) name += ' ';
    name += part; previous = part;
  }
  if (name.empty() || name.size() > 96) return false;
  out = {id, name}; return true;
}
bool parseSearch(const std::string& body, std::vector<Location>& out) {
  const size_t a = body.find('['), b = body.rfind(']');
  if (a == std::string::npos || b == std::string::npos || b < a) return false;
  Json root(cJSON_ParseWithLength(body.data() + a, b - a + 1));
  if (!cJSON_IsArray(root.get())) return false;
  std::vector<Location> result;
  const cJSON* item = nullptr;
  cJSON_ArrayForEach(item, root.get()) {
    const auto parts = split(field(item, "ref"), '~');
    if (parts.size() < 10 || !validAreaId(parts[0]) || parts[2].empty()) continue;
    if (std::any_of(result.begin(), result.end(), [&](const Location& l){ return l.id == parts[0]; })) continue;
    std::string name = parts[2];
    if (!parts[4].empty() && parts[4] != parts[2]) name += " · " + parts[4];
    if (!parts[9].empty() && parts[9] != parts[4] && parts[9] != parts[2]) name += " · " + parts[9];
    if (name.size() > 96) continue;
    result.push_back({parts[0], name});
    if (result.size() >= 20) break;
  }
  out = result; return true;
}
std::string localDate(uint32_t epoch) {
  time_t t = static_cast<time_t>(epoch) + 8 * 3600;
  const tm* local = gmtime(&t);
  char date[20] = {};
  if (local) strftime(date, sizeof(date), "%Y-%m-%d", local);
  return date;
}
bool parseWeather(const std::string& body, const std::string& currentDate, WeatherData& out) {
  if (body.size() > 16384 || !validDate(currentDate)) return false;
  Json sk(cJSON_Parse(object(body, "dataSK").c_str()));
  Json fc(cJSON_Parse(object(body, "fc").c_str()));
  if (!cJSON_IsObject(sk.get()) || !cJSON_IsObject(fc.get())) return false;
  WeatherData data;
  data.city = field(sk.get(), "cityname");
  if (!validate::location(data.city)) return false;
  if (!temperature(field(sk.get(), "temp"), data.nowTemp)) return false;
  data.nowHumidity = field(sk.get(), "SD");
  if (!data.nowHumidity.empty() && data.nowHumidity.back() == '%') data.nowHumidity.pop_back();
  if (!validate::numberText(data.nowHumidity.c_str(), 0, 100)) return false;
  const Condition* now = FindCondition(field(sk.get(), "weathercode"));
  data.nowText = now ? now->text : "暂无";
  data.nowIcon = mapIcon(now ? now->icon : 999);
  const std::string next = nextDate(currentDate);
  const cJSON* days = cJSON_GetObjectItemCaseSensitive(fc.get(), "f");
  if (!cJSON_IsArray(days)) return false;
  bool todayFound = false, tomorrowFound = false;
  std::string previous;
  const cJSON* day = nullptr;
  cJSON_ArrayForEach(day, days) {
    const auto date = forecastDate(field(day, "fi"), currentDate);
    if (date.empty() || (!previous.empty() && date <= previous)) return false;
    previous = date;
    if (date != currentDate && date != next) continue;
    auto& target = date == currentDate ? data.today : data.tomorrow;
    if (!temperature(field(day, "fc"), target.tempMax)) {
      // Some evening updates omit the daytime high. Never invent a temperature.
      if (date != currentDate || !field(day, "fc").empty()) return false;
      target.tempMax = "--";
    }
    if (!temperature(field(day, "fd"), target.tempMin)) return false;
    if (target.tempMax != "--" && atoi(target.tempMin.c_str()) > atoi(target.tempMax.c_str())) return false;
    const auto* night = FindCondition(field(day, "fb"));
    const auto* daytime = FindCondition(field(day, "fa"));
    if (!daytime && field(day, "fa").empty()) daytime = night;
    target.textDay = daytime ? daytime->text : "暂无";
    target.textNight = night ? night->text : "暂无";
    target.iconDay = mapIcon(daytime ? daytime->icon : 999);
    target.iconNight = mapIcon(night ? night->icon : 999);
    if (date == currentDate) todayFound = true; else tomorrowFound = true;
  }
  if (!todayFound || !tomorrowFound) return false;
  const std::string aqi = field(sk.get(), "aqi");
  if (validate::numberText(aqi.c_str(), 0, 500)) {
    const float value = strtof(aqi.c_str(), nullptr);
    if (value == floorf(value)) {
      data.aqi = aqi;
      data.airQuality = value <= 50 ? "优" : value <= 100 ? "良" : value <= 150 ? "轻度污染" :
        value <= 200 ? "中度污染" : value <= 300 ? "重度污染" : "严重污染";
    }
  }
  data.date = currentDate; data.dateLine = currentDate + " " + weekday(currentDate);
  if (!lunarDate(currentDate, data.lunar)) return false;
  prepareMessage(data); out = data; return true;
}
} // namespace weather
