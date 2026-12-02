#include "ui/feature_pages.h"

#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "calendar/cn_calendar.h"
#include "epd/canvas.h"
#include "kit/kit.h"

namespace ui {
namespace {

using kit::Align;
using kit::Font;
using kit::Rect;
using kit::Style;

int textWidth(kit::Screen& s, const std::string& t, Font f) { return s.textWidth(t.c_str(), Style{f}); }

// A line in Medium24 when it fits `width`, otherwise Small12.
Font fitFont(kit::Screen& s, const std::string& t, int width) {
  return textWidth(s, t, Font::Medium24) <= width ? Font::Medium24 : Font::Small12;
}

// Big number + unit centred in [left, left + width): the largest digits that
// fit (70 px only when `tall` space allows, then 60 and 32 px).
void bigNumber(kit::Screen& s, int number, const char* prefix, const char* unit, int left, int width, int top,
               bool tall = true) {
  const std::string n = kit::str("%d", number);
  const int prefixW = prefix ? 28 : 0, unitW = 24, gap = 4;
  Font f = Font::Num32;
  for (Font candidate : {Font::Num70, Font::Num60, Font::Num32}) {
    if (candidate == Font::Num70 && !tall) continue;
    if (prefixW + textWidth(s, n, candidate) + gap + unitW <= width) { f = candidate; break; }
  }
  const int w = textWidth(s, n, f), h = s.lineHeight(Style{f});
  const int x = left + (width - prefixW - w - gap - unitW) / 2;
  const int baseline = top + h;  // the unit sits on the bottom of the digits
  if (prefix) s.text({x, baseline - 26, 24, 24}, prefix, Style{Font::Medium24});
  s.text({x + prefixW, top, w, h}, n.c_str(), Style{f});
  s.text({x + prefixW + w + gap, baseline - 26, unitW, 24}, unit, Style{Font::Medium24});
}

std::string lunarLabel(int month, int day) {
  static const char* const months[] = {"正", "二", "三", "四", "五", "六", "七", "八", "九", "十", "冬", "腊"};
  static const char* const days[] = {"初一", "初二", "初三", "初四", "初五", "初六", "初七", "初八", "初九", "初十",
                                     "十一", "十二", "十三", "十四", "十五", "十六", "十七", "十八", "十九", "二十",
                                     "廿一", "廿二", "廿三", "廿四", "廿五", "廿六", "廿七", "廿八", "廿九", "三十"};
  if (month < 1 || month > 12 || day < 1 || day > 30) return "";
  return std::string("农历") + months[month - 1] + "月" + days[day - 1];
}

void drawCountdown(kit::Screen& s, const kit::Context& ctx, const CountdownSettings& c) {
  const std::string title = "距离" + c.name + "还有";
  const Font titleFont = fitFont(s, title, 250);
  s.text({10, titleFont == Font::Medium24 ? 8 : 14, 250, 24}, title.c_str(), Style{titleFont});

  int days = 0;
  std::string label;
  if (c.lunar) {
    days = kit::daysUntilLunarAnnual(ctx, c.lunarMonth, c.lunarDay);
    label = lunarLabel(c.lunarMonth, c.lunarDay);
  } else if (c.yearly) {
    days = kit::daysUntilAnnual(ctx, c.date.month, c.date.day);
    label = kit::str("每年%d月%d日", c.date.month, c.date.day);
  } else {
    days = kit::daysUntil(ctx, c.date.year, c.date.month, c.date.day);
    label = kit::str("%d年%d月%d日", c.date.year, c.date.month, c.date.day);
  }
  if (c.lunar && days < 0) {
    s.text({10, 52, 276, 24}, "日期超出农历范围", Style{Font::Medium24, Align::Center});
  } else if (days > 0) {
    bigNumber(s, days, nullptr, "天", 0, kit::kScreenW, 34);
  } else if (days == 0) {
    s.text({10, 52, 276, 24}, "就是今天！", Style{Font::Medium24, Align::Center});
  } else {
    s.text({10, 52, 276, 24}, kit::str("已经过去 %d 天", -days).c_str(), Style{Font::Medium24, Align::Center});
  }
  s.hline(10, 285, 109);
  s.text({10, 113, 140, 12}, label.c_str());
  if (!c.motto.empty()) s.text({150, 113, 136, 12}, c.motto.c_str(), Style{Font::Small12, Align::Right});
}

void drawAnniversary(kit::Screen& s, const kit::Context& ctx, const AnniversarySettings& a, const uint8_t* photo) {
  const int day = kit::daysSince(ctx, a.start.year, a.start.month, a.start.day) + 1;  // start day = 1
  if (photo) {
    s.image(0, 0, kit::Image{static_cast<uint16_t>(features::kPhotoSide), static_cast<uint16_t>(features::kPhotoSide), photo});
    const int left = 136, width = 156;
    s.text({left, 12, width - 30, 24}, a.title.c_str(), Style{Font::Medium24});
    if (day >= 1) bigNumber(s, day, nullptr, "天", left, width, 38, false);
    else s.text({left, 52, width, 24}, kit::str("还有%d天", 1 - day).c_str(), Style{Font::Medium24});
    if (!a.note.empty()) s.text({left, 100, width, 26}, a.note.c_str(), Style{Font::Small12, Align::Left, kit::VAlign::Bottom});
    return;
  }
  s.text({10, 10, 250, 24}, a.title.c_str(), Style{Font::Medium24, Align::Center});
  if (day >= 1) bigNumber(s, day, "第", "天", 0, kit::kScreenW, 36);
  else s.text({10, 52, 276, 24}, kit::str("还有 %d 天开始", 1 - day).c_str(), Style{Font::Medium24, Align::Center});
  if (!a.note.empty()) s.text({10, 113, 276, 12}, a.note.c_str(), Style{Font::Small12, Align::Center});
}

void drawCard(kit::Screen& s, const CardSettings& c) {
  int textWidthMax = 272;
  if (!c.qr.empty()) {
    int size = 0, qrX = 196, qrY = 16;
    if (!s.qr(qrX, qrY, c.qr.c_str(), 3, &size)) {
      qrX = 200; qrY = 10;
      if (!s.qr(qrX, qrY, c.qr.c_str(), 2, &size)) size = 0;
    }
    if (size > 0) {
      const std::string caption = c.qrCaption.empty() ? "扫码加我" : c.qrCaption;
      if (qrY + size + 4 + 12 <= kit::kScreenH)
        s.text({qrX - 10, qrY + size + 4, size + 20, 12}, caption.c_str(), Style{Font::Small12, Align::Center});
      textWidthMax = 176;
    }
  }
  const bool big = textWidth(s, c.name, Font::Large36) <= textWidthMax;
  const Font nameFont = big ? Font::Large36 : fitFont(s, c.name, textWidthMax);
  s.text({12, big ? 12 : 20, textWidthMax, 36}, c.name.c_str(), Style{nameFont});
  if (!c.role.empty()) s.text({12, 56, textWidthMax, 24}, c.role.c_str(), Style{fitFont(s, c.role, textWidthMax)});
  s.hline(12, 12 + textWidthMax - 1, 88, 2);
  if (!c.line.empty()) s.text({12, 96, textWidthMax, 28}, c.line.c_str(), Style{Font::Small12});
}

// Own lines: one line up to 11 characters, else split near the middle
// (preferring a punctuation mark) into two lines of at most 11.
void splitLine(const std::string& text, std::string& a, std::string& b) {
  std::vector<std::string> chars;
  for (size_t i = 0; i < text.size();) {
    const unsigned char c = static_cast<unsigned char>(text[i]);
    const size_t len = c < 0x80 ? 1 : (c & 0xe0) == 0xc0 ? 2 : (c & 0xf0) == 0xe0 ? 3 : 4;
    chars.push_back(text.substr(i, len));
    i += len;
  }
  a.clear(); b.clear();
  if (chars.size() <= 11) { a = text; return; }
  size_t cut = (chars.size() + 1) / 2;
  int best = 100;
  static const char* const marks[] = {"，", "。", "、", "；", "！", "？", ",", ".", ";", "!", "?", " "};
  for (size_t i = 1; i < chars.size(); ++i) {
    bool mark = false;
    for (const char* m : marks) mark = mark || chars[i - 1] == m;
    const int distance = static_cast<int>(i) - static_cast<int>(chars.size()) / 2;
    if (mark && i <= 11 && chars.size() - i <= 11 && std::abs(distance) < best) { best = std::abs(distance); cut = i; }
  }
  for (size_t i = 0; i < chars.size(); ++i) (i < cut ? a : b) += chars[i];
}

void drawQuote(kit::Screen& s, const kit::Context& ctx, const QuoteSettings& q) {
  s.text({10, 4, 80, 12}, "每日一句");
  const std::string today = kit::dateText(ctx) + " " + kit::weekdayName(ctx);
  s.text({100, 4, 158, 12}, today.c_str(), Style{Font::Small12, Align::Right});
  s.hline(10, 285, 20);
  if (q.mine && !q.lines.empty()) {
    const std::string& line = q.lines[static_cast<size_t>(kit::dailyIndex(ctx, static_cast<int>(q.lines.size())))];
    std::string a, b;
    splitLine(line, a, b);
    if (b.empty()) s.text({10, 50, 276, 24}, a.c_str(), Style{Font::Medium24, Align::Center});
    else {
      s.text({10, 36, 276, 24}, a.c_str(), Style{Font::Medium24, Align::Center});
      s.text({10, 68, 276, 24}, b.c_str(), Style{Font::Medium24, Align::Center});
    }
    return;
  }
  const Poem& p = kPoems[poemIndex(kit::todayNumber(ctx))];
  s.text({10, 32, 276, 24}, p.line1, Style{Font::Medium24, Align::Center});
  s.text({10, 64, 276, 24}, p.line2, Style{Font::Medium24, Align::Center});
  if (q.showSource) s.text({10, 108, 276, 12}, (std::string("—— ") + p.source).c_str(), Style{Font::Small12, Align::Right});
}

}  // namespace

unsigned poemIndex(int dayNumber) {
  // A step coprime to the count visits every poem once per kPoemCount days and
  // keeps lines of the same poem apart on consecutive days.
  const long long n = kPoemCount;
  long long i = (static_cast<long long>(dayNumber) * 37) % n;
  if (i < 0) i += n;
  return static_cast<unsigned>(i);
}

bool drawFeaturePage(epd::Canvas& canvas, uint8_t page, const AppConfig& config, uint32_t now, const uint8_t* photo) {
  if (page < static_cast<uint8_t>(Page::Countdown) || page > static_cast<uint8_t>(Page::Quote)) return false;
  canvas.clear();
  kit::resetDiag();
  kit::Screen s(canvas);
  const kit::Context ctx = kit::makeContext(now, config.epdType.c_str());
  switch (static_cast<Page>(page)) {
    case Page::Countdown: drawCountdown(s, ctx, config.countdown); break;
    case Page::Anniversary: drawAnniversary(s, ctx, config.anniversary, config.anniversary.photo ? photo : nullptr); break;
    case Page::Card: drawCard(s, config.card); break;
    default: drawQuote(s, ctx, config.quote); break;
  }
  s.fill(kit::kBattery, false);  // the battery icon is drawn here afterwards
  return true;
}

}  // namespace ui
