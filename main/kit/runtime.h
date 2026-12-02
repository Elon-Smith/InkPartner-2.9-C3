#pragma once
// Firmware side of the page kit: page kinds, rotation, and the registry of
// custom pages compiled from main/custom/pages.def. Custom pages are fixed at
// build time and never stored in /config.json; the phone setup page keeps
// choosing only the built-in pages.
#include <cstdint>
#include <string>
#include <vector>

namespace epd { class Canvas; }

namespace kit {

// Custom page ids in RTC/rotation: kCustomBase + index in pages.def.
constexpr uint8_t kCustomBase = 0x40;
constexpr uint8_t kMaxCustomPages = 16;

enum class PageKind : uint8_t { Weather, Local, Stock };
// Where custom pages go relative to the pages chosen in the setup page.
enum class Placement : uint8_t { After, Before, Only };

// Pure helpers (rotation.cpp).
PageKind kindOf(uint8_t page);  // Stock only for the two stock pages
bool isCustom(uint8_t page);
// Built-in pages from the config plus `count` custom pages, without the
// custom pages whose bit is set in `faulted`. Never empty.
std::vector<uint8_t> rotationFor(const std::vector<uint8_t>& configured, size_t count,
                                 Placement placement, uint32_t faulted);
// "weather", "calendar", "chart", "list", or "c.<slug>" for custom pages.
std::string pageLabel(uint8_t page);
std::string rotationLabel(const std::vector<uint8_t>& rotation);

// Compiled registry (registry.cpp; replaced by a fake in the app tests).
size_t customCount();
Placement customPlacement();
const char* customHash();               // 8 hex digits identifying main/custom/**
const char* customSlug(uint8_t page);   // nullptr unless a compiled custom page
const char* customTitle(uint8_t page);  // title given in IP29_PAGE, nullptr as above
std::vector<uint8_t> rotation(const std::vector<uint8_t>& configured);
// Clears the canvas and draws custom page `page` under the crash guard.
bool render(uint8_t page, epd::Canvas& canvas, uint32_t now, const char* screen);
// Next redraw of a custom page (local midnight for anything else).
uint32_t pageNextRefresh(uint8_t page, uint32_t now);
// Text for the weather page's bottom line instead of the news ("": news).
std::string weatherFooter(uint32_t now);
// Call once per boot, before rotation(). When a custom page's render did not
// finish (crash, hang) it is skipped until the next build; returns its slug.
const char* checkGuard(bool powerOn);

}  // namespace kit
