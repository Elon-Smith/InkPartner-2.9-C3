#pragma once
// 128x296 1-bpp framebuffer with the original layout coordinate system:
// x runs along the short (128 px) edge, y along the long (296 px) edge, and
// text advances along y. Bit order: byte index y*16 + x/8, MSB = lowest x,
// 0 = black. Fonts are raw glyph files (indexed by UCS-2 code) on a filesystem.
#include <cstddef>
#include <cstdint>

namespace epd {

constexpr int kWidth = 128;
constexpr int kHeight = 296;
constexpr size_t kFrameBytes = kWidth * kHeight / 8;  // 4736

enum class Font : uint8_t { Text12, Digits32, Icon32, Icon50, Icon80 };

class Canvas {
public:
  // fontRoot: directory holding font12, font32, weathericon32/50/80 (copied).
  explicit Canvas(const char* fontRoot);

  uint8_t* buffer() { return frame_; }
  const uint8_t* buffer() const { return frame_; }
  const char* fontRoot() const { return fontRoot_; }  // directory of the font files

  void clear();  // all white
  void setFont(Font font);
  void setScale(uint8_t scale) { scale_ = scale; }

  // UTF-8 text (1-, 2- and 3-byte sequences; at most 99 characters).
  void drawText(int16_t x, int16_t y, const char* utf8);
  // Measure Text12 with the same glyph advances/wrapping as drawText, without
  // changing canvas state. Reject missing glyphs and text beyond the box.
  bool fitsText12(int16_t x, int16_t y, const char* utf8, uint8_t lines = 2) const;
  // Advance of `utf8` in the current font at scale 1, matching drawText on one
  // line (proportional Latin, fixed-width CJK). Used to right-align and center.
  int16_t measureText(const char* utf8) const;
  // One glyph of the current font by its code point / icon index.
  void drawGlyph(int16_t x, int16_t y, uint16_t code);
  // Bitmap in the same column-major format as glyphs.
  void drawBitmap(int16_t x, int16_t y, int16_t width, int16_t height, const uint8_t* bits);

  void drawXLine(int start, int end, int x);  // pixels (x, start..end)
  void drawYLine(int start, int end, int y);  // pixels (start..end, y)
  void invert(int xStart, int xEnd, int yStart, int yEnd);  // end-exclusive
  void setPixel(int x, int y);

private:
  void drawCodes(int16_t x, int16_t y, const uint16_t* codes, size_t count);
  void blitGlyph(int16_t x, int16_t y, const uint8_t* glyph);
  size_t glyphBytes() const;

  alignas(4) uint8_t frame_[kFrameBytes];
  char fontRoot_[64];
  const char* fontFile_ = "font12";
  uint8_t fontWidth_ = 12;
  uint8_t fontHeight_ = 12;
  uint8_t scale_ = 1;
  int16_t cursor_ = 0;
};

}  // namespace epd
