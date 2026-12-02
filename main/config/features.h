#pragma once
// Content of the built-in pages set on the phone (2026-12-01): countdown,
// anniversary, personal card and daily quote. Stored in /config.json; a page
// with nothing filled in is not shown. Character limits follow what fits on
// the 296 x 128 screen and are checked here for both the setup page (strict:
// a clear message) and the saved file (lenient: a bad section is dropped, the
// rest of the configuration still loads).
#include <cstdint>
#include <string>
#include <vector>

struct cJSON;

struct CalendarDay {
  int year = 0, month = 0, day = 0;
  bool valid() const {  // a real Gregorian date in 1900..2099
    if (year < 1900 || year > 2099 || month < 1 || month > 12 || day < 1) return false;
    const int days[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    const bool leap = (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
    return day <= days[month - 1] + (month == 2 && leap ? 1 : 0);
  }
};

struct CountdownSettings {
  std::string name;        // "考研": shown as 距离考研还有
  CalendarDay date;        // Gregorian target
  bool lunar = false;      // count to a lunar date instead (every year)
  int lunarMonth = 0, lunarDay = 0;
  bool yearly = false;     // Gregorian date repeats every year
  std::string motto;       // optional bottom line
  bool ready() const {
    if (name.empty()) return false;
    return lunar ? lunarMonth >= 1 && lunarMonth <= 12 && lunarDay >= 1 && lunarDay <= 30 : date.valid();
  }
};

struct AnniversarySettings {
  std::string title;       // "我们在一起"
  CalendarDay start;       // day 1
  std::string note;        // optional bottom line
  bool photo = false;      // /photo.bin (128 x 128, 1 bpp) is shown on the left
  bool ready() const { return !title.empty() && start.valid(); }
};

struct CardSettings {
  std::string name, role, line;  // name required; role and line optional
  std::string qr;                // optional QR content (URL or text)
  std::string qrCaption;         // under the QR code, default 扫码加我
  bool ready() const { return !name.empty(); }
};

struct QuoteSettings {
  bool enabled = false;
  bool mine = false;             // the buyer's own lines instead of the built-in poems
  bool showSource = true;        // author and title under a built-in poem
  std::vector<std::string> lines;  // own lines, one per day in order
  bool ready() const { return enabled && (!mine || !lines.empty()); }
};

namespace features {

// Limits in characters (UTF-8 code points), QR in bytes.
constexpr size_t kCountdownName = 8, kCountdownMotto = 12;
constexpr size_t kAnniversaryTitle = 6, kAnniversaryNote = 16;
constexpr size_t kCardName = 6, kCardRole = 10, kCardLine = 28, kCardCaption = 6, kCardQrBytes = 120;
constexpr size_t kQuoteLines = 30, kQuoteLine = 22;
constexpr size_t kPhotoSide = 128, kPhotoBytes = kPhotoSide * kPhotoSide / 8;  // 2048
constexpr const char* kPhotoFile = "photo.bin";

size_t characters(const std::string& utf8);  // code points; SIZE_MAX if not valid UTF-8

// Parse one section ({"name":..., ...}). False with a message for the phone
// when a value is invalid; `out` is unchanged then.
bool parseCountdown(const cJSON* item, CountdownSettings& out, std::string& error);
bool parseAnniversary(const cJSON* item, AnniversarySettings& out, std::string& error);
bool parseCard(const cJSON* item, CardSettings& out, std::string& error);
bool parseQuote(const cJSON* item, QuoteSettings& out, std::string& error);

// Sections as JSON objects (always all keys, for the setup page and the file).
cJSON* toJson(const CountdownSettings& s);
cJSON* toJson(const AnniversarySettings& s);
cJSON* toJson(const CardSettings& s);
cJSON* toJson(const QuoteSettings& s);

}  // namespace features
