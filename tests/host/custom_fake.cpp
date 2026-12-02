#include "custom_fake.h"

namespace customfake {
size_t count;
kit::Placement placement;
uint32_t faulted;
std::string footer;
const char* fault;
std::vector<uint8_t> rendered;
uint32_t nextRefresh;
void reset() {
  count = 0; placement = kit::Placement::After; faulted = 0; footer.clear(); fault = nullptr;
  rendered.clear(); nextRefresh = 0;
}
}  // namespace customfake

namespace kit {
namespace {
const char* const kSlugs[] = {"kaoyan", "photo", "card", "poem"};
}
size_t customCount() { return customfake::count; }
Placement customPlacement() { return customfake::placement; }
const char* customHash() { return "feedbeef"; }
const char* customSlug(uint8_t page) {
  if (!isCustom(page) || static_cast<size_t>(page - kCustomBase) >= customfake::count) return nullptr;
  return kSlugs[(page - kCustomBase) % 4];
}
const char* customTitle(uint8_t page) { return customSlug(page); }
std::vector<uint8_t> rotation(const std::vector<uint8_t>& configured) {
  return rotationFor(configured, customfake::count, customfake::placement, customfake::faulted);
}
bool render(uint8_t page, epd::Canvas&, uint32_t, const char*) {
  if (!customSlug(page)) return false;
  customfake::rendered.push_back(page);
  return true;
}
uint32_t pageNextRefresh(uint8_t, uint32_t now) {
  return customfake::nextRefresh ? customfake::nextRefresh : now + 86400;
}
std::string weatherFooter(uint32_t) { return customfake::footer; }
const char* checkGuard(bool) { return customfake::fault; }
}  // namespace kit
