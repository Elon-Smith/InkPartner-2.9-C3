#include "check.h"
#include "news/news.h"
#include "news/rss.h"
#include "board/retained.h"
#include "ui/layout.h"
#include <algorithm>
#include <cstring>
#include <fstream>

namespace newsfake {
constexpr uint32_t now = 1794744000;  // 2026-11-15 12:00 UTC
std::string body, etag, modified;
int status = 200, requests = 0;
bool failed = false, cancelled = false;
std::string item(const std::string& title, const std::string& date = "Sun, 15 Nov 2026 18:12:38 +0800") {
  return "<item><title>" + title + "</title><description>ignored body</description><pubDate>" + date + "</pubDate></item>";
}
std::string feed(const std::string& items) { return "<?xml version=\"1.0\"?><rss version=\"2.0\"><channel><title>频道</title>" + items + "</channel></rss>"; }
bool fits(void* ctx, const std::string& text) { return ui::messageFits(*static_cast<epd::Canvas*>(ctx), true, text); }
void init() { status = 200; requests = 0; failed = cancelled = false; body = feed(item("国内新航线开通")); etag.clear(); modified.clear(); }
HttpBodyAction parse(news::Rss& parser, const std::string& xml, size_t chunk) {
  HttpBodyAction result = HttpBodyAction::Continue;
  for (size_t p = 0; p < xml.size() && result == HttpBodyAction::Continue; p += chunk)
    result = parser.consume(xml.data() + p, std::min(chunk, xml.size() - p));
  return result;
}
}
HttpResponse httpsNewsGet(uint32_t budget, const HttpStream& stream, operation::Cancel) {
  using namespace newsfake;
  ++requests; CHECK(budget == 4000);
  etag = stream.ifNoneMatch ? stream.ifNoneMatch : "";
  modified = stream.ifModifiedSince ? stream.ifModifiedSince : "";
  HttpResponse response; response.status = status; response.cancelled = cancelled;
  response.etag = "\"sample\""; response.lastModified = "Sun, 15 Nov 2026 10:13:00 GMT";
  if (failed || cancelled) return response;
  if (status == 304) { response.transportOk = true; return response; }
  for (size_t p = 0; p < body.size(); p += 7) {
    auto action = stream.consume(stream.context, body.data() + p, std::min(size_t(7), body.size() - p));
    if (action == HttpBodyAction::Complete) { response.transportOk = true; break; }
    if (action == HttpBodyAction::Reject) break;
  }
  return response;
}

TEST(news_dates_timezones_and_publication_age) {
  uint32_t cn = 0, utc = 0, west = 0;
  CHECK(news::parseDate("Sun, 15 Nov 2026 18:12:38 +0800", cn));
  CHECK(news::parseDate("Sun, 15 Nov 2026 10:12:38 GMT", utc));
  CHECK(news::parseDate("Sun, 15 Nov 2026 05:12:38 -0500", west));
  CHECK(cn == utc && utc == west && utc == 1794737558);
  CHECK(news::fresh(cn, cn + 86400)); CHECK(!news::fresh(cn, cn + 86401)); CHECK(!news::fresh(cn, cn - 1));
  for (const auto& date : {"Sat, 29 Feb 2025 10:00:00 GMT", "Sun, 15 Nov 2026 24:00:00 GMT", "Sun, 15 Nov 2026 10:00:00 +0860", "2025-06-05", "Sun, 15 Nov 2026 10:00:00 GMT junk"})
    CHECK(!news::parseDate(date, utc));
  CHECK(news::parseDate("Thu, 29 Feb 2024 10:00:00 GMT", utc));
}
TEST(news_streaming_complete_short_title_cdata_and_entities) {
  using namespace newsfake;
  epd::Canvas canvas(check::path("assets/fs").c_str()); news::Fits fit{fits, &canvas};
  const std::string longTitle = "这是一条肯定超出右下角两行文字区域的完整新闻标题不能截断";
  const auto xml = feed(item("旧新闻", "Thu, 05 Jun 2025 12:00:00 +0800") + item(longTitle) +
      item("未来新闻", "Sun, 15 Nov 2026 22:00:00 +0800") + item("<![CDATA[A&B]]> &#x65B0;&#38395;&amp;速递"));
  for (size_t chunk : {1, 2, 7, 1024}) {
    news::Rss parser(now, fit);
    CHECK(parse(parser, xml, chunk) == HttpBodyAction::Complete);
    CHECK(parser.title() == "A&B 新闻&速递");
  }
  news::Rss parser(now, fit);
  CHECK(parse(parser, feed("<!-- <item>fake</item> --><?ignore x?>" + item("最新要闻")), 1) == HttpBodyAction::Complete);
  CHECK(parser.title() == "最新要闻");
}
TEST(news_bad_items_are_skipped_and_malformed_feeds_are_rejected) {
  using namespace newsfake;
  epd::Canvas canvas(check::path("assets/fs").c_str()); news::Fits fit{fits, &canvas};
  for (const auto& bad : {std::string("bad\xf0\x9f\x98\x80"), std::string("bad\xc0\xaf"), std::string("&unknown;"),
                         std::string("<b>嵌套标题</b>"), std::string(900, 'a'), std::string("&#0;"), std::string("&#xD800;")}) {
    news::Rss parser(now, fit);
    CHECK(parse(parser, feed(item(bad) + item("有效新闻")), 3) == HttpBodyAction::Complete);
    CHECK(parser.title() == "有效新闻");
  }
  for (const auto& xml : {"<rss><channel></rss>", "<!DOCTYPE rss SYSTEM 'file:///secret'><rss>", "<html><body>error</body></html>"}) {
    news::Rss parser(now, fit); CHECK(parse(parser, xml, 1) == HttpBodyAction::Reject);
  }
  news::Rss incomplete(now, fit);
  CHECK(parse(incomplete, "<rss><channel><item><title>未完成", 2) == HttpBodyAction::Continue);
  CHECK(incomplete.title().empty());
  news::Rss bounded(now, fit);
  CHECK(parse(bounded, "<rss><channel><description>" + std::string(33000, 'x'), 1024) == HttpBodyAction::Reject);
}
TEST(news_actual_glyph_width_and_missing_font) {
  epd::Canvas canvas(check::path("assets/fs").c_str());
  std::string chinese;
  for (int i = 0; i < 24; ++i) chinese += "中";
  CHECK(ui::messageFits(canvas, true, chinese)); CHECK(!ui::messageFits(canvas, true, chinese + "中"));
  CHECK(ui::messageFits(canvas, true, "中新：2026年新航线开通"));
  CHECK(ui::messageFits(canvas, true, std::string(30, '1')));  // proportional ASCII, over 24 characters
  CHECK(!ui::messageFits(canvas, true, std::string(90, 'W')));
  CHECK(!ui::messageFits(canvas, true, "bad\xf0\x9f\x98\x80"));
  epd::Canvas missing("/missing-font-directory"); CHECK(!ui::messageFits(missing, true, "中新：新闻"));
}
TEST(news_cache_304_failures_expiry_and_cancellation) {
  using namespace newsfake; init();
  epd::Canvas canvas(check::path("assets/fs").c_str()); news::Fits fit{fits, &canvas}; news::Cache cache{};
  CHECK(news::fetch(cache, now, fit) == news::Result::Updated); CHECK(requests == 1); CHECK(etag.empty());
  CHECK(news::message(cache, now, fit) == "中新：国内新航线开通");
  const auto before = cache;
  status = 304; CHECK(news::fetch(cache, now + 60, fit) == news::Result::NotModified);
  CHECK(etag == "\"sample\""); CHECK(!modified.empty()); CHECK(cache.publishedAt == before.publishedAt);
  CHECK(news::fetch(cache, before.publishedAt + 86401, fit) == news::Result::Failed);
  CHECK(etag.empty() && modified.empty()); CHECK(news::message(cache, before.publishedAt + 86401, fit).empty());
  status = 200; failed = true;
  CHECK(news::fetch(cache, now, fit) == news::Result::Failed); CHECK(!news::message(cache, now, fit).empty());
  cancelled = true; CHECK(news::fetch(cache, now, fit) == news::Result::Cancelled);
  CHECK(memcmp(&cache, &before, sizeof(cache)) == 0);
  failed = cancelled = false; body = feed(item(std::string(120, 'W')));
  CHECK(news::fetch(cache, now, fit) == news::Result::Failed); CHECK(memcmp(&cache, &before, sizeof(cache)) == 0);
  news::Cache broken{}; memset(broken.title, 'a', sizeof(broken.title)); broken.publishedAt = now;
  CHECK(news::message(broken, now, fit).empty());
}
TEST(news_rtc_retention_checksum_and_cold_reset) {
  retained::load(false);
  auto& cache = retained::state().news;
  strcpy(cache.title, "有效新闻"); cache.publishedAt = newsfake::now; retained::save();
  CHECK(retained::load(true)); CHECK(std::string(retained::state().news.title) == "有效新闻");
  retained::state().news.title[0] ^= 1; CHECK(!retained::load(true)); CHECK(retained::state().news.title[0] == 0);
  strcpy(retained::state().news.title, "有效新闻"); retained::save();
  CHECK(!retained::load(false)); CHECK(retained::state().news.title[0] == 0);
}
