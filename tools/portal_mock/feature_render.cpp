// Host stand-in for the device's /api/v1/preview (developer tool for the
// portal mock server): reads {"page","epoch","countdown",...,"photo_hex"} from
// the file in argv[2] and prints the same JSON the device returns, drawn by the
// real feature page code and fonts (argv[1] = workspace root).
#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <unistd.h>

#include "cJSON.h"
#include "config/app_config.h"
#include "config/features.h"
#include "epd/canvas.h"
#include "kit/kit.h"
#include "ui/feature_pages.h"
#include "ui/layout.h"

static std::string base64(const uint8_t* data, size_t size) {
  static const char* t = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  std::string out;
  for (size_t i = 0; i < size; i += 3) {
    const uint32_t n = (uint32_t(data[i]) << 16) | (i + 1 < size ? uint32_t(data[i + 1]) << 8 : 0) | (i + 2 < size ? data[i + 2] : 0);
    out += t[(n >> 18) & 63]; out += t[(n >> 12) & 63];
    out += i + 1 < size ? t[(n >> 6) & 63] : '='; out += i + 2 < size ? t[n & 63] : '=';
  }
  return out;
}

int main(int argc, char** argv) {
  if (argc < 3 || chdir(argv[1]) != 0) return 2;
  std::ifstream in(argv[2], std::ios::binary);
  std::stringstream ss; ss << in.rdbuf();
  cJSON* doc = cJSON_Parse(ss.str().c_str());
  if (!doc) return 3;
  AppConfig cfg;
  std::string error;
  if (const cJSON* s = cJSON_GetObjectItemCaseSensitive(doc, "countdown")) features::parseCountdown(s, cfg.countdown, error);
  if (const cJSON* s = cJSON_GetObjectItemCaseSensitive(doc, "anniversary")) features::parseAnniversary(s, cfg.anniversary, error);
  if (const cJSON* s = cJSON_GetObjectItemCaseSensitive(doc, "card")) features::parseCard(s, cfg.card, error);
  if (const cJSON* s = cJSON_GetObjectItemCaseSensitive(doc, "quote")) features::parseQuote(s, cfg.quote, error);
  uint8_t photo[features::kPhotoBytes] = {};
  const cJSON* hex = cJSON_GetObjectItemCaseSensitive(doc, "photo_hex");
  const bool hasPhoto = cJSON_IsString(hex) && strlen(hex->valuestring) == 2 * sizeof(photo);
  if (hasPhoto) for (size_t i = 0; i < sizeof(photo); ++i) sscanf(hex->valuestring + 2 * i, "%2hhx", &photo[i]);
  cfg.anniversary.photo = hasPhoto;
  const cJSON* name = cJSON_GetObjectItemCaseSensitive(doc, "page");
  const cJSON* epoch = cJSON_GetObjectItemCaseSensitive(doc, "epoch");
  uint8_t page = kPageCount;
  for (uint8_t p = uint8_t(Page::Countdown); p < kPageCount; ++p)
    if (cJSON_IsString(name) && !strcmp(name->valuestring, config::pageName(p))) page = p;
  if (page == kPageCount) return 4;
  epd::Canvas canvas("assets/fs");
  ui::drawFeaturePage(canvas, page, cfg, cJSON_IsNumber(epoch) ? uint32_t(epoch->valuedouble) : 1796000000u,
                      hasPhoto ? photo : nullptr);
  const kit::Diag d = kit::diag();
  ui::drawBatteryIcon(canvas, 4);
  printf("{\"frame\":\"%s\",\"ready\":%s,\"overflow\":%d,\"missing\":\"%s\"}\n", base64(canvas.buffer(), epd::kFrameBytes).c_str(),
         config::pageReady(cfg, page) ? "true" : "false", d.overflow, d.missingText);
  cJSON_Delete(doc);
  return 0;
}
