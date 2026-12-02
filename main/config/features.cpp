#include "config/features.h"

#include <climits>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>

#include "cJSON.h"

namespace features {
namespace {

// Trimmed text without control characters within `limit` characters.
bool clean(std::string value, size_t limit, std::string& out, std::string& error, const char* label) {
  const size_t first = value.find_first_not_of(" 	");
  const size_t last = value.find_last_not_of(" 	");
  value = first == std::string::npos ? "" : value.substr(first, last - first + 1);
  for (unsigned char c : value)
    if (c < 0x20 || c == 0x7f) { error = std::string(label) + "里不能有换行或特殊符号"; return false; }
  const size_t n = characters(value);
  if (n == SIZE_MAX) { error = std::string(label) + "包含无法识别的字符"; return false; }
  if (n > limit) { error = std::string(label) + "最多 " + std::to_string(limit) + " 个字"; return false; }
  out = value;
  return true;
}

bool text(const cJSON* obj, const char* key, size_t limit, std::string& out, std::string& error,
          const char* label) {
  const cJSON* item = cJSON_GetObjectItemCaseSensitive(obj, key);
  if (!item) return true;  // keep the current value
  if (!cJSON_IsString(item) || !item->valuestring) { error = std::string(label) + "格式不正确"; return false; }
  return clean(item->valuestring, limit, out, error, label);
}

bool flag(const cJSON* obj, const char* key, bool& out, std::string& error) {
  const cJSON* item = cJSON_GetObjectItemCaseSensitive(obj, key);
  if (!item) return true;
  if (!cJSON_IsBool(item)) { error = "设置格式不正确"; return false; }
  out = cJSON_IsTrue(item);
  return true;
}

bool integer(const cJSON* obj, const char* key, int low, int high, int& out, std::string& error) {
  const cJSON* item = cJSON_GetObjectItemCaseSensitive(obj, key);
  if (!item) return true;
  if (!cJSON_IsNumber(item) || !std::isfinite(item->valuedouble) || item->valuedouble != std::floor(item->valuedouble) ||
      item->valuedouble < low || item->valuedouble > high) { error = "日期不正确"; return false; }
  out = static_cast<int>(item->valuedouble);
  return true;
}

// "2026-12-19" or "" (cleared).
bool date(const cJSON* obj, const char* key, CalendarDay& out, std::string& error) {
  const cJSON* item = cJSON_GetObjectItemCaseSensitive(obj, key);
  if (!item) return true;
  if (!cJSON_IsString(item) || !item->valuestring) { error = "日期格式不正确"; return false; }
  const std::string s = item->valuestring;
  if (s.empty()) { out = {}; return true; }
  CalendarDay d;
  char tail = 0;
  if (s.size() != 10 || sscanf(s.c_str(), "%4d-%2d-%2d%c", &d.year, &d.month, &d.day, &tail) != 3 || !d.valid()) {
    error = "请选择 1900–2099 年之间的日期";
    return false;
  }
  out = d;
  return true;
}

void addDate(cJSON* obj, const char* key, const CalendarDay& d) {
  char buf[16] = "";
  if (d.valid()) snprintf(buf, sizeof(buf), "%04d-%02d-%02d", d.year, d.month, d.day);
  cJSON_AddStringToObject(obj, key, buf);
}

bool object(const cJSON* item, std::string& error) {
  if (cJSON_IsObject(item)) return true;
  error = "设置格式不正确";
  return false;
}

bool onlyKeys(const cJSON* item, std::initializer_list<const char*> keys, std::string& error) {
  const cJSON* child = nullptr;
  cJSON_ArrayForEach(child, item) {
    bool known = false;
    for (const char* k : keys) known = known || (child->string && !strcmp(child->string, k));
    if (!known) { error = "设置格式不正确"; return false; }
  }
  return true;
}

}  // namespace

size_t characters(const std::string& s) {
  size_t count = 0;
  for (size_t i = 0; i < s.size();) {
    const unsigned char c = static_cast<unsigned char>(s[i]);
    const size_t len = c < 0x80 ? 1 : (c & 0xe0) == 0xc0 ? 2 : (c & 0xf0) == 0xe0 ? 3 : (c & 0xf8) == 0xf0 ? 4 : 0;
    if (!len || i + len > s.size()) return SIZE_MAX;
    for (size_t k = 1; k < len; ++k)
      if ((static_cast<unsigned char>(s[i + k]) & 0xc0) != 0x80) return SIZE_MAX;
    i += len;
    ++count;
  }
  return count;
}

bool parseCountdown(const cJSON* item, CountdownSettings& out, std::string& error) {
  if (!object(item, error) ||
      !onlyKeys(item, {"name", "date", "lunar", "lunar_month", "lunar_day", "yearly", "motto"}, error)) return false;
  CountdownSettings s = out;
  if (!text(item, "name", kCountdownName, s.name, error, "倒数的事情") ||
      !date(item, "date", s.date, error) || !flag(item, "lunar", s.lunar, error) ||
      !integer(item, "lunar_month", 0, 12, s.lunarMonth, error) || !integer(item, "lunar_day", 0, 30, s.lunarDay, error) ||
      !flag(item, "yearly", s.yearly, error) || !text(item, "motto", kCountdownMotto, s.motto, error, "底部一句话"))
    return false;
  if (s.lunar) s.yearly = true;  // a lunar date always means the next one
  out = s;
  return true;
}

bool parseAnniversary(const cJSON* item, AnniversarySettings& out, std::string& error) {
  if (!object(item, error) || !onlyKeys(item, {"title", "date", "note", "photo"}, error)) return false;
  AnniversarySettings s = out;
  if (!text(item, "title", kAnniversaryTitle, s.title, error, "纪念日标题") || !date(item, "date", s.start, error) ||
      !text(item, "note", kAnniversaryNote, s.note, error, "底部小字") || !flag(item, "photo", s.photo, error))
    return false;
  out = s;
  return true;
}

bool parseCard(const cJSON* item, CardSettings& out, std::string& error) {
  if (!object(item, error) || !onlyKeys(item, {"name", "role", "line", "qr", "qr_caption"}, error)) return false;
  CardSettings s = out;
  if (!text(item, "name", kCardName, s.name, error, "名字") || !text(item, "role", kCardRole, s.role, error, "第二行") ||
      !text(item, "line", kCardLine, s.line, error, "第三行") ||
      !text(item, "qr", 1000, s.qr, error, "二维码内容") ||
      !text(item, "qr_caption", kCardCaption, s.qrCaption, error, "二维码下面的字"))
    return false;
  if (s.qr.size() > kCardQrBytes) { error = "二维码内容太长，请换成更短的链接"; return false; }
  out = s;
  return true;
}

bool parseQuote(const cJSON* item, QuoteSettings& out, std::string& error) {
  if (!object(item, error) || !onlyKeys(item, {"enabled", "mine", "source", "lines"}, error)) return false;
  QuoteSettings s = out;
  if (!flag(item, "enabled", s.enabled, error) || !flag(item, "mine", s.mine, error) ||
      !flag(item, "source", s.showSource, error)) return false;
  const cJSON* lines = cJSON_GetObjectItemCaseSensitive(item, "lines");
  if (lines) {
    if (!cJSON_IsArray(lines)) { error = "设置格式不正确"; return false; }
    std::vector<std::string> next;
    const cJSON* line = nullptr;
    cJSON_ArrayForEach(line, lines) {
      std::string value;
      if (!cJSON_IsString(line) || !line->valuestring) { error = "设置格式不正确"; return false; }
      if (!clean(line->valuestring, kQuoteLine, value, error, "每句")) return false;
      if (!value.empty()) next.push_back(value);
    }
    if (next.size() > kQuoteLines) { error = "最多 30 句"; return false; }
    s.lines = next;
  }
  out = s;
  return true;
}

cJSON* toJson(const CountdownSettings& s) {
  cJSON* o = cJSON_CreateObject();
  cJSON_AddStringToObject(o, "name", s.name.c_str());
  addDate(o, "date", s.date);
  cJSON_AddBoolToObject(o, "lunar", s.lunar);
  cJSON_AddNumberToObject(o, "lunar_month", s.lunarMonth);
  cJSON_AddNumberToObject(o, "lunar_day", s.lunarDay);
  cJSON_AddBoolToObject(o, "yearly", s.yearly);
  cJSON_AddStringToObject(o, "motto", s.motto.c_str());
  return o;
}

cJSON* toJson(const AnniversarySettings& s) {
  cJSON* o = cJSON_CreateObject();
  cJSON_AddStringToObject(o, "title", s.title.c_str());
  addDate(o, "date", s.start);
  cJSON_AddStringToObject(o, "note", s.note.c_str());
  cJSON_AddBoolToObject(o, "photo", s.photo);
  return o;
}

cJSON* toJson(const CardSettings& s) {
  cJSON* o = cJSON_CreateObject();
  cJSON_AddStringToObject(o, "name", s.name.c_str());
  cJSON_AddStringToObject(o, "role", s.role.c_str());
  cJSON_AddStringToObject(o, "line", s.line.c_str());
  cJSON_AddStringToObject(o, "qr", s.qr.c_str());
  cJSON_AddStringToObject(o, "qr_caption", s.qrCaption.c_str());
  return o;
}

cJSON* toJson(const QuoteSettings& s) {
  cJSON* o = cJSON_CreateObject();
  cJSON_AddBoolToObject(o, "enabled", s.enabled);
  cJSON_AddBoolToObject(o, "mine", s.mine);
  cJSON_AddBoolToObject(o, "source", s.showSource);
  cJSON* lines = cJSON_AddArrayToObject(o, "lines");
  for (const auto& l : s.lines) cJSON_AddItemToArray(lines, cJSON_CreateString(l.c_str()));
  return o;
}

}  // namespace features
