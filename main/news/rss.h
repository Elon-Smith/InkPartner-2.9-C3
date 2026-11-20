#pragma once
#include <array>
#include <string>
#include "news/news.h"
#include "net/https.h"

namespace news {
// Bounded streaming RSS 2.0 subset: skip descriptions, comments and PIs;
// collect only direct item/title and item/pubDate, including CDATA/entities.
// A complete suitable item is sufficient; the unread suffix is not required.
class Rss {
public:
  Rss(uint32_t now, Fits fits) : now_(now), fits_(fits) {}
  HttpBodyAction consume(const char* data, size_t length);
  const std::string& title() const { return selected_; }
  uint32_t publishedAt() const { return published_; }
private:
  enum class Mode { Text, Tag, Comment, Cdata, Pi };
  Mode mode_ = Mode::Text;
  std::array<std::string, 12> stack_;
  size_t depth_ = 0, received_ = 0;
  std::string token_, tail_, raw_, title_, date_, selected_;
  uint32_t now_, published_ = 0;
  Fits fits_;
  char quote_ = 0;
  bool root_ = false, bad_ = false, badItem_ = false, titleSeen_ = false, dateSeen_ = false;
  bool item() const;
  std::string* field();
  void append(char c, bool literal = false);
  void flush();
  void tag();
  void close();
};
}  // namespace news
