// Calendar facts, stock parsing/schedule and the calendar/stock page layouts.
#include <cstring>
#include <fstream>

#include "calendar/cn_calendar.h"
#include "check.h"
#include "config/app_config.h"
#include "epd/canvas.h"
#include "stock/stock.h"
#include "ui/layout.h"
#include "ui/pages.h"

namespace {

// 2026-11-26 12:05:57 China time.
constexpr uint32_t kThursdayNoon = 1795665957;

uint32_t china(int y, int m, int d, int hh, int mm) {
  return static_cast<uint32_t>(cal::daysFromCivil(y, m, d) * 86400LL + hh * 3600 + mm * 60 - 8 * 3600);
}

const char* kQuotes =
    "v_sh000001=\"1~上证指数~000001~3475.46~3476.47~3490.14~272683623~0~0~0.00~0~0.00~0~0.00~0~0.00~0~0.00~0~0.00~0~0.00~0~0.00~0~0.00~0~0.00~0~~20261126120500~-1.01~-0.03~3497.81~3469.65~3475.46/272683623/368718942106~272683623~36871894~0.56~15.96~~3497.81\";\n"
    "v_sz300750=\"51~宁德时代~300750~268.40~263.60~264.00~1~1~1~0~0~0~0~0~0~0~0~0~0~0~0~0~0~0~0~0~0~0~0~~20261126120503~4.80~1.82~270.00~263.10~x~1~123456~0.5~20~~1\";\n"
    "v_pv_none_match=\"1\";\n";

void write(const epd::Canvas& canvas, const char* name) {
  std::ofstream out(check::path(std::string("build/host-tests/") + name), std::ios::binary);
  out << "P5\n296 128\n255\n";
  for (int y = 0; y < 128; ++y)
    for (int x = 0; x < 296; ++x) {
      const unsigned char pixel = canvas.buffer()[x * 16 + y / 8] & (0x80 >> (y % 8)) ? 255 : 0;
      out.write(reinterpret_cast<const char*>(&pixel), 1);
    }
}

bool batteryCornerWhite(const epd::Canvas& c) {
  for (int col = ui::kBatteryIconRight - ui::kBatteryIconWidth + 1; col <= ui::kBatteryIconRight; ++col)
    for (int row = 0; row < ui::kBatteryIconHeight; ++row)
      if (!(c.buffer()[col * 16 + row / 8] & (0x80 >> (row % 8)))) return false;
  return true;
}

stock::Series fakeSeries(double prev, int count) {
  stock::Series s;
  s.date = "20261126";
  for (int i = 0; i < count; ++i) s.price[i] = static_cast<float>(prev * (1 + 0.004 * __builtin_sin(i / 17.0) - 0.00002 * i));
  s.count = count;
  return s;
}

}  // namespace

TEST(calendar_dates_and_weekdays) {
  const cal::Date d = cal::localDate(kThursdayNoon);
  CHECK(d.year == 2026 && d.month == 11 && d.day == 26 && d.weekday == 4);
  CHECK(cal::localDate(china(2026, 11, 26, 23, 59)).day == 26);
  CHECK(cal::localDate(china(2026, 11, 27, 0, 0)).day == 27);
  CHECK(cal::nextLocalMidnight(kThursdayNoon) == china(2026, 11, 27, 0, 0));
  CHECK(cal::nextLocalMidnight(china(2026, 11, 27, 0, 0)) == china(2026, 11, 28, 0, 0));
  CHECK(cal::daysInMonth(2028, 2) == 29 && cal::daysInMonth(2100, 2) == 28 && cal::daysInMonth(2026, 11) == 30);
  CHECK(cal::civilFromDays(cal::daysFromCivil(2026, 11, 1)).weekday == 0);  // a Sunday
}

TEST(calendar_solar_terms_match_published_dates) {
  struct T { int y, i, day; } known[] = {
      {2024, 2, 4}, {2024, 5, 20}, {2024, 6, 4}, {2024, 11, 21}, {2024, 23, 21},
      {2025, 0, 5}, {2025, 2, 3}, {2025, 6, 4}, {2025, 11, 21}, {2025, 17, 23}, {2025, 23, 21},
      {2026, 2, 4}, {2026, 3, 18}, {2026, 6, 5}, {2026, 11, 21}, {2026, 21, 22}, {2026, 22, 7}, {2026, 23, 22},
      {2027, 6, 5}, {2027, 23, 22}, {2019, 0, 5}, {2021, 23, 21}, {2008, 9, 21}};
  for (const auto& t : known) {
    if (cal::solarTermDay(t.y, t.i) != t.day)
      std::fprintf(stderr, "  %d %s: %d != %d\n", t.y, cal::solarTermName(t.i), cal::solarTermDay(t.y, t.i), t.day);
    CHECK(cal::solarTermDay(t.y, t.i) == t.day);
  }
  CHECK(std::strcmp(cal::solarTermOn({2026, 11, 22, 0}), "小雪") == 0);
  CHECK(cal::solarTermOn({2026, 11, 23, 0}) == nullptr);
}

TEST(calendar_festivals_and_countdown) {
  CHECK(std::strcmp(cal::festivalOn({2026, 2, 17, 0}), "春节") == 0);
  CHECK(std::strcmp(cal::festivalOn({2026, 2, 16, 0}), "除夕") == 0);
  CHECK(std::strcmp(cal::festivalOn({2026, 9, 25, 0}), "中秋节") == 0);
  CHECK(std::strcmp(cal::festivalOn({2026, 6, 19, 0}), "端午节") == 0);
  CHECK(std::strcmp(cal::festivalOn({2026, 4, 5, 0}), "清明") == 0);
  const auto f = cal::nextFestival({2026, 11, 26, 4});
  CHECK(f.name && std::strcmp(f.name, "元旦") == 0 && f.days == 36);
  const auto today = cal::nextFestival({2026, 10, 1, 4});
  CHECK(today.name && std::strcmp(today.name, "国庆节") == 0 && today.days == 0);
}

TEST(stock_codes_are_validated) {
  std::vector<std::string> codes;
  CHECK(stock::parseCodes("SH600519, sz000001 sh600519", codes));
  CHECK(codes.size() == 2 && codes[0] == "sh600519" && codes[1] == "sz000001");
  CHECK(stock::joinCodes(codes) == "sh600519,sz000001");
  CHECK(!stock::parseCodes("", codes));
  CHECK(!stock::parseCodes("600519", codes));
  CHECK(!stock::parseCodes("sh60051a", codes));
  CHECK(!stock::parseCodes("sh000001,sh000002,sh000003,sh000004,sh000005,sh000006", codes));
}

TEST(stock_quotes_parse_and_skip_unknown_lines) {
  std::vector<stock::Quote> q;
  CHECK(stock::parseQuotes(kQuotes, q));
  CHECK(q.size() == 2);
  CHECK(q[0].code == "sh000001" && q[0].name == "上证指数" && q[0].price == "3475.46" && !q[0].up());
  CHECK(q[0].changePercent == "-0.03" && q[0].high == "3497.81" && q[0].low == "3469.65");
  CHECK(q[0].amountWan == 36871894.0 && q[0].stamp == "20261126120500");
  CHECK(q[1].up() && q[1].change == "4.80");
  CHECK(!stock::parseQuotes("v_sh000001=\"1~x~000001~abc\";", q));
}

TEST(stock_minute_stream_parses_in_any_chunking) {
  const std::string body =
      "{\"code\":0,\"msg\":\"\",\"data\":{\"sh000001\":{\"data\":{\"data\":[\"0930 3490.14 4730979 5408591854.20\","
      "\"0931 3485.92 22438250 27623180891.90\",\"1130 3480.00 1 1\",\"1301 3481.50 1 1\",\"1500 3470.10 1 1\"],"
      "\"date\":\"20261126\"},\"qt\":{}}}}";
  for (size_t chunk : {size_t(1), size_t(3), size_t(7), body.size()}) {
    stock::MinuteParser p;
    stock::MinuteParser::Action a = stock::MinuteParser::Action::Continue;
    for (size_t i = 0; i < body.size() && a == stock::MinuteParser::Action::Continue; i += chunk)
      a = p.feed(body.data() + i, std::min(chunk, body.size() - i));
    CHECK(a == stock::MinuteParser::Action::Complete);
    CHECK(p.series().date == "20261126" && p.series().count == 241);
    CHECK(p.series().price[0] > 3490.1f && p.series().price[120] == 3480.0f && p.series().price[121] == 3481.5f);
  }
  stock::MinuteParser bad;
  CHECK(bad.feed("{\"data\":[\"09x0 1 1 1\"]", 22) == stock::MinuteParser::Action::Reject);
  CHECK(stock::sessionIndex(930) == 0 && stock::sessionIndex(1130) == 120 && stock::sessionIndex(1300) == 120 &&
        stock::sessionIndex(1301) == 121 && stock::sessionIndex(1500) == 240 && stock::sessionIndex(1200) == -1);
}

TEST(stock_refresh_follows_trading_sessions) {
  CHECK(stock::nextRefresh(china(2026, 11, 26, 8, 0), false) == china(2026, 11, 26, 9, 31));
  CHECK(stock::nextRefresh(china(2026, 11, 26, 9, 31) + 5, false) == china(2026, 11, 26, 9, 46));
  CHECK(stock::nextRefresh(china(2026, 11, 26, 11, 31) + 5, false) == china(2026, 11, 26, 13, 1));
  CHECK(stock::nextRefresh(china(2026, 11, 26, 14, 46) + 5, false) == china(2026, 11, 26, 15, 2));
  CHECK(stock::nextRefresh(china(2026, 11, 26, 15, 2) + 5, false) == china(2026, 11, 27, 9, 31));
  CHECK(stock::nextRefresh(china(2026, 11, 27, 15, 3), false) == china(2026, 11, 30, 9, 31));  // Friday -> Monday
  CHECK(stock::nextRefresh(china(2026, 11, 28, 10, 0), false) == china(2026, 11, 30, 9, 31));  // Saturday
  CHECK(stock::nextRefresh(china(2026, 11, 26, 9, 31) + 5, true) == china(2026, 11, 27, 9, 31));
  CHECK(stock::marketClosedToday("20261125150000", china(2026, 11, 26, 9, 31)));
  CHECK(!stock::marketClosedToday("20261126093100", china(2026, 11, 26, 9, 31)));
  CHECK(!stock::marketClosedToday("20261125150000", china(2026, 11, 26, 9, 0)));
}

TEST(config_pages_and_stocks_round_trip) {
  std::vector<uint8_t> pages;
  CHECK(config::parsePages("calendar,weather,list", pages));
  CHECK(pages.size() == 3 && pages[0] == uint8_t(Page::Calendar) && pages[2] == uint8_t(Page::StockList));
  CHECK(config::joinPages(pages) == "calendar,weather,list");
  CHECK(!config::parsePages("weather,weather", pages) && !config::parsePages("", pages) && !config::parsePages("clock", pages));
  AppConfig c;
  c.wifiSsid = "home"; c.wifiPassword = "password"; c.locationAuto = true;
  c.pages = {uint8_t(Page::StockChart), uint8_t(Page::Weather)};
  c.stocks = {"sh600519", "sz000001"};
  const std::string json = config::serialize(c);
  AppConfig back;
  CHECK(config::parse(json.data(), json.size(), back));
  CHECK(back.pages == c.pages && back.stocks == c.stocks);
  // Older v4 files without the new keys keep the weather page only.
  std::string old = json;
  old.erase(old.find(",\"pages\""), old.find("\"stocks\"") - old.find(",\"pages\""));
  old.erase(old.find("\"stocks\""), old.find("}") - old.find("\"stocks\""));
  if (old[old.size() - 2] == ',') old.erase(old.size() - 2, 1);
  CHECK(config::parse(old.data(), old.size(), back));
  CHECK(back.pages.size() == 1 && back.pages[0] == uint8_t(Page::Weather) && back.stocks.size() == 1);
}

TEST(pages_render_and_keep_battery_corner) {
  epd::Canvas canvas(check::path("assets/fs").c_str());
  CHECK(canvas.measureText("") == 0);
  canvas.setFont(epd::Font::Text12);
  CHECK(canvas.measureText("一二") == 24);
  CHECK(canvas.measureText("11") > 6 && canvas.measureText("11") < 16);

  ui::drawCalendar(canvas, cal::localDate(kThursdayNoon));
  CHECK(batteryCornerWhite(canvas));
  write(canvas, "page-calendar.pgm");
  ui::drawCalendar(canvas, {2026, 3, 1, 0});  // six-week month
  CHECK(batteryCornerWhite(canvas));
  write(canvas, "page-calendar-6rows.pgm");

  std::vector<stock::Quote> q;
  CHECK(stock::parseQuotes(kQuotes, q));
  ui::drawStockChart(canvas, q[0], fakeSeries(q[0].prevCloseValue, 121), kThursdayNoon);
  CHECK(batteryCornerWhite(canvas));
  write(canvas, "page-chart.pgm");
  ui::drawStockChart(canvas, q[1], fakeSeries(q[1].prevCloseValue, 241), kThursdayNoon);
  write(canvas, "page-chart-up.pgm");

  std::vector<stock::Quote> list = {q[0], q[1], q[0], q[1], q[0]};
  list[2].name = "贵州茅台"; list[2].price = "1465.19"; list[3].name = "招商银行"; list[3].price = "45.12";
  list[4].name = "中证500指数基金";
  std::vector<stock::Series> s;
  for (const auto& x : list) s.push_back(fakeSeries(x.prevCloseValue, 121));
  ui::drawStockList(canvas, list, s, kThursdayNoon);
  CHECK(batteryCornerWhite(canvas));
  write(canvas, "page-list.pgm");
  ui::drawStockFailed(canvas);
  write(canvas, "page-stock-error.pgm");
}
