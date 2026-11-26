#include "epd/canvas.h"

#include <cstdio>
#include <cstring>

#include "epd/raster.h"

namespace epd {
namespace {

constexpr size_t kMaxGlyphBytes = 1300;  // 80x80 icon = 800 bytes
constexpr size_t kMaxTextBytes = 199;
constexpr size_t kMaxChars = 99;

uint8_t glyphBuffer[kMaxGlyphBytes];

// UTF-8 to UCS-2, accepting the same subset and limits as the original driver.
size_t decodeUtf8(const char* text, uint16_t* out) {
  char copy[kMaxTextBytes + 1];
  size_t length = 0;
  while (length < kMaxTextBytes && text[length] != '\0') length++;
  memcpy(copy, text, length);
  copy[length] = '\0';
  const auto* code = reinterpret_cast<const uint8_t*>(copy);

  size_t i = 0, count = 0;
  while (code[i] != '\0' && count < kMaxChars) {
    const uint8_t c = code[i];
    if (c <= 0x7f) {
      out[count++] = c;
      i++;
    } else if ((c & 0xe0) == 0xc0 && code[i + 1] != '\0' && (code[i + 1] & 0xc0) == 0x80) {
      const uint8_t lo = static_cast<uint8_t>((c << 6) + (code[i + 1] & 0x3f));
      const uint8_t hi = static_cast<uint8_t>((c >> 2) & 0x07);
      out[count++] = static_cast<uint16_t>(hi << 8 | lo);
      i += 2;
    } else if ((c & 0xf0) == 0xe0 && code[i + 1] != '\0' && code[i + 2] != '\0' &&
               (code[i + 1] & 0xc0) == 0x80 && (code[i + 2] & 0xc0) == 0x80) {
      const uint8_t lo = static_cast<uint8_t>((code[i + 1] << 6) + (code[i + 2] & 0x7f));
      const uint8_t hi = static_cast<uint8_t>((c << 4) + ((code[i + 1] >> 2) & 0x0f));
      out[count++] = static_cast<uint16_t>(hi << 8 | lo);
      i += 3;
    } else {
      i++;
    }
  }
  return count;
}

FILE* openFont(const char* root, const char* file) {
  char path[96];
  snprintf(path, sizeof(path), "%s/%s", root, file);
  return fopen(path, "rb");
}

bool readGlyph(FILE* f, size_t offset, size_t size) {
  return fseek(f, static_cast<long>(offset), SEEK_SET) == 0 &&
         fread(glyphBuffer, 1, size, f) == size;
}

}  // namespace

Canvas::Canvas(const char* fontRoot) {
  snprintf(fontRoot_, sizeof(fontRoot_), "%s", fontRoot ? fontRoot : "");
  clear();
}

void Canvas::clear() { memset(frame_, 0xff, sizeof(frame_)); }

void Canvas::setFont(Font font) {
  switch (font) {
    case Font::Text12: fontFile_ = "font12"; fontWidth_ = fontHeight_ = 12; break;
    case Font::Digits32: fontFile_ = "font32"; fontWidth_ = fontHeight_ = 32; break;
    case Font::Icon32: fontFile_ = "weathericon32"; fontWidth_ = fontHeight_ = 32; break;
    case Font::Icon50: fontFile_ = "weathericon50"; fontWidth_ = fontHeight_ = 50; break;
    case Font::Icon80: fontFile_ = "weathericon80"; fontWidth_ = fontHeight_ = 80; break;
  }
}

size_t Canvas::glyphBytes() const {
  return static_cast<size_t>((fontHeight_ + 7) / 8) * fontWidth_;
}

void Canvas::blitGlyph(int16_t x, int16_t y, const uint8_t* glyph) {
  const raster::Target target = {frame_, sizeof(frame_), kWidth, kHeight};
  const auto result = raster::drawXbm(target, x, y, fontWidth_, fontHeight_, scale_, glyph);
  if (result.hasInk) cursor_ = result.cursor;
}

void Canvas::drawBitmap(int16_t x, int16_t y, int16_t width, int16_t height,
                        const uint8_t* bits) {
  const raster::Target target = {frame_, sizeof(frame_), kWidth, kHeight};
  const auto result = raster::drawXbm(target, x, y, width, height, scale_, bits);
  if (scale_ == 1 && result.hasInk) cursor_ = result.cursor;
}

void Canvas::drawText(int16_t x, int16_t y, const char* utf8) {
  if (utf8 == nullptr) return;
  uint16_t codes[kMaxChars + 1];
  const size_t count = decodeUtf8(utf8, codes);
  drawCodes(x, y, codes, count);
}

bool Canvas::fitsText12(int16_t x, int16_t y, const char* utf8, uint8_t lines) const {
  if (!utf8 || !*utf8 || strlen(utf8) > kMaxTextBytes || !lines || x < 0 || y < 0) return false;
  uint16_t codes[kMaxChars + 1];
  const size_t count = decodeUtf8(utf8, codes);
  // Detect the decoder's character limit and any skipped unsupported bytes.
  size_t bytes = 0;
  for (size_t i = 0; i < count; ++i) bytes += codes[i] < 0x80 ? 1 : codes[i] < 0x800 ? 2 : 3;
  if (bytes != strlen(utf8)) return false;
  FILE* f = openFont(fontRoot_, "font12");
  if (!f) return false;
  uint8_t glyph[24];
  int line = 0, advance = 0, cursor = 0;
  bool ok = true;
  for (size_t i = 0; i < count && ok; ++i) {
    const uint16_t code = codes[i];
    if (code < 0x20 || code == 0x7f || (code >= 0xd800 && code <= 0xdfff) || line >= lines ||
        x + line * 13 + 12 > kWidth || y + advance + 12 > kHeight ||
        fseek(f, static_cast<long>(code) * 24, SEEK_SET) != 0 || fread(glyph, 1, sizeof(glyph), f) != sizeof(glyph)) {
      ok = false; break;
    }
    bool ink = false;
    for (int column = 0; column < 12; ++column) {
      if (glyph[column * 2] || (glyph[column * 2 + 1] & 0xf0)) { ink = true; cursor = column; }
    }
    if (!ink && code != ' ') { ok = false; break; }
    // drawCodes retains the previous cursor for a blank space glyph.
    advance += code < 0xff ? cursor + 1 : 12;
    if (y + advance + (code < 0xff ? 6 : 12) >= kHeight - 1) { ++line; advance = cursor = 0; }
  }
  fclose(f);
  return ok;
}

int16_t Canvas::measureText(const char* utf8) const {
  if (utf8 == nullptr || !*utf8) return 0;
  const size_t size = glyphBytes();
  if (size == 0 || size > kMaxGlyphBytes) return 0;
  uint16_t codes[kMaxChars + 1];
  const size_t count = decodeUtf8(utf8, codes);
  FILE* f = openFont(fontRoot_, fontFile_);
  if (f == nullptr) return 0;
  const size_t stride = static_cast<size_t>((fontHeight_ + 7) / 8);
  const uint8_t lastMask = raster::topBitMask(static_cast<uint8_t>(fontHeight_ - 8 * (stride - 1)));
  uint8_t glyph[kMaxGlyphBytes];
  int advance = 0, cursor = 0;
  for (size_t i = 0; i < count; i++) {
    if (fseek(f, static_cast<long>(codes[i]) * static_cast<long>(size), SEEK_SET) != 0 ||
        fread(glyph, 1, size, f) != size) continue;
    if (codes[i] >= 0xff) { advance += fontWidth_; continue; }
    for (int column = 0; column < fontWidth_; ++column) {
      const uint8_t* bytes = glyph + column * stride;
      bool ink = false;
      for (size_t b = 0; b < stride && !ink; ++b) ink = (b + 1 == stride ? bytes[b] & lastMask : bytes[b]) != 0;
      if (ink) cursor = column;
    }
    advance += cursor + 1;
  }
  fclose(f);
  return static_cast<int16_t>(advance);
}

void Canvas::drawGlyph(int16_t x, int16_t y, uint16_t code) {
  const size_t size = glyphBytes();
  if (size == 0 || size > kMaxGlyphBytes) return;
  FILE* f = openFont(fontRoot_, fontFile_);
  if (f == nullptr) return;
  if (readGlyph(f, static_cast<size_t>(code) * size, size)) blitGlyph(x, y, glyphBuffer);
  fclose(f);
}

void Canvas::drawCodes(int16_t x, int16_t y, const uint16_t* codes, size_t count) {
  cursor_ = 0;
  const size_t size = glyphBytes();
  if (size == 0 || size > kMaxGlyphBytes) return;
  FILE* f = openFont(fontRoot_, fontFile_);
  if (f == nullptr) return;
  const int width = fontWidth_, height = fontHeight_, yMax = kHeight;
  int xMove = 0, yMove = 0;
  for (size_t i = 0; i < count; i++) {
    const size_t offset = static_cast<size_t>(codes[i]) * size;
    if (!readGlyph(f, offset, size)) continue;
    blitGlyph(static_cast<int16_t>(x + xMove), static_cast<int16_t>(y + yMove), glyphBuffer);
    const bool narrow = codes[i] < 0xff;  // Latin glyphs use proportional advance.
    if (narrow && scale_ == 1) {
      yMove += cursor_ + 1;
      if (y + yMove + width / 2 >= yMax - 1) { xMove += height + 1; yMove = 0; cursor_ = 0; }
    } else if (narrow && scale_ == 2) {
      yMove += cursor_ + 2;
      if (y + yMove + width >= yMax - 1) { xMove += height + 1; yMove = 0; cursor_ = 0; }
    } else if (scale_ == 2) {
      yMove += width * 2;
      if (y + yMove + width * 2 >= yMax - 1) { xMove += height * 2 + 2; yMove = 0; cursor_ = 0; }
    } else {
      yMove += width;
      if (y + yMove + width >= yMax - 1) { xMove += height + 1; yMove = 0; cursor_ = 0; }
    }
  }
  fclose(f);
}

void Canvas::setPixel(int x, int y) {
  if (x < 0 || y < 0 || x >= kWidth || y >= kHeight) return;
  frame_[static_cast<size_t>(y) * (kWidth / 8) + x / 8] &= static_cast<uint8_t>(~(0x80 >> (x % 8)));
}

void Canvas::drawXLine(int start, int end, int x) {
  for (int i = start; i <= end; i++) setPixel(x, i);
}

void Canvas::drawYLine(int start, int end, int y) {
  for (int i = start; i <= end; i++) setPixel(i, y);
}

void Canvas::invert(int xStart, int xEnd, int yStart, int yEnd) {
  for (int x = xStart; x < xEnd; x++) {
    if (x < 0 || x >= kWidth) continue;
    for (int y = yStart; y < yEnd; y++) {
      if (y < 0 || y >= kHeight) continue;
      frame_[static_cast<size_t>(y) * (kWidth / 8) + x / 8] ^= static_cast<uint8_t>(0x80 >> (x % 8));
    }
  }
}

}  // namespace epd
