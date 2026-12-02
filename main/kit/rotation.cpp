#include "kit/runtime.h"

#include "config/app_config.h"

namespace kit {

bool isCustom(uint8_t page) { return page >= kCustomBase && page < kCustomBase + kMaxCustomPages; }

PageKind kindOf(uint8_t page) {
  if (page == static_cast<uint8_t>(Page::StockChart) || page == static_cast<uint8_t>(Page::StockList))
    return PageKind::Stock;
  if (page == static_cast<uint8_t>(Page::Calendar) || isCustom(page) ||
      (page >= static_cast<uint8_t>(Page::Countdown) && page < kPageCount))
    return PageKind::Local;
  return PageKind::Weather;
}

std::vector<uint8_t> rotationFor(const std::vector<uint8_t>& configured, size_t count,
                                 Placement placement, uint32_t faulted) {
  std::vector<uint8_t> builtIn, custom;
  for (uint8_t p : configured) {
    if (p >= kPageCount) continue;
    bool seen = false;
    for (uint8_t q : builtIn) seen = seen || q == p;
    if (!seen) builtIn.push_back(p);
  }
  if (builtIn.empty()) builtIn.push_back(static_cast<uint8_t>(Page::Weather));
  if (count > kMaxCustomPages) count = kMaxCustomPages;
  for (size_t i = 0; i < count; ++i)
    if (!(faulted & (1u << i))) custom.push_back(static_cast<uint8_t>(kCustomBase + i));
  if (custom.empty()) return builtIn;
  if (placement == Placement::Only) return custom;
  std::vector<uint8_t> out = placement == Placement::Before ? custom : builtIn;
  const auto& tail = placement == Placement::Before ? builtIn : custom;
  out.insert(out.end(), tail.begin(), tail.end());
  return out;
}

std::string pageLabel(uint8_t page) {
  if (page < kPageCount) return config::pageName(page);
  const char* slug = customSlug(page);
  return std::string("c.") + (slug ? slug : "?");
}

std::string rotationLabel(const std::vector<uint8_t>& rotation) {
  std::string out;
  for (uint8_t p : rotation) {
    if (!out.empty()) out += ',';
    out += pageLabel(p);
  }
  return out;
}

}  // namespace kit
