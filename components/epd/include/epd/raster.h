#pragma once
// Column-major XBM/glyph blitter for the 1-bpp direct framebuffer.
// Source data: `width` columns, each ceil(height/8) bytes, MSB first. Column n
// lands on framebuffer row yMove+n; bit k lands on framebuffer x xMove+k.
// Source zeroes are transparent: destination pixels are only ever set black.
#include <cstddef>
#include <cstdint>

namespace epd::raster {

struct Target {
  uint8_t* buffer;
  size_t bufferSize;
  int xDot;
  int yDot;
};

struct DrawResult {
  bool hasInk;
  int16_t cursor;  // last source column (scaled) that contained ink
};

inline uint8_t topBitMask(uint8_t count) {
  if (count == 0) return 0;
  if (count >= 8) return 0xff;
  return static_cast<uint8_t>(0xffU << (8 - count));
}

inline uint8_t spreadNibble(uint8_t value) {
  value &= 0x0f;
  value = static_cast<uint8_t>((value | (value << 2)) & 0x33);
  value = static_cast<uint8_t>((value | (value << 1)) & 0x55);
  return value;
}

inline uint8_t doubleNibble(uint8_t value) {
  const uint8_t spread = spreadNibble(value);
  return static_cast<uint8_t>(spread | (spread << 1));
}

inline uint16_t doubleByte(uint8_t value) {
  return static_cast<uint16_t>((static_cast<uint16_t>(doubleNibble(value >> 4)) << 8) |
                               doubleNibble(value));
}

inline uint8_t extractSegment(uint16_t pixels, uint8_t offset, uint8_t count) {
  const uint16_t shifted = static_cast<uint16_t>(static_cast<uint32_t>(pixels) << offset);
  return static_cast<uint8_t>(shifted >> (16 - count));
}

inline void blendRow(const Target& t, int row, int startX, uint16_t pixels, uint8_t count) {
  if (t.buffer == nullptr || count == 0 || row < 0 || row >= t.yDot) return;
  const int endX = startX + count;
  if (endX <= 0 || startX >= t.xDot) return;
  int pixel = startX < 0 ? 0 : startX;
  const int clippedEnd = endX > t.xDot ? t.xDot : endX;
  uint8_t sourceOffset = static_cast<uint8_t>(pixel - startX);
  const size_t rowBytes = static_cast<size_t>(t.xDot) / 8;
  while (pixel < clippedEnd) {
    const uint8_t byteOffset = static_cast<uint8_t>(pixel & 7);
    const int available = 8 - byteOffset;
    const uint8_t segment =
        static_cast<uint8_t>(clippedEnd - pixel < available ? clippedEnd - pixel : available);
    const uint8_t bits = extractSegment(pixels, sourceOffset, segment);
    const uint8_t mask = static_cast<uint8_t>(bits << (8 - byteOffset - segment));
    const size_t index = static_cast<size_t>(row) * rowBytes + static_cast<size_t>(pixel) / 8;
    if (mask != 0 && index < t.bufferSize) t.buffer[index] &= static_cast<uint8_t>(~mask);
    pixel += segment;
    sourceOffset = static_cast<uint8_t>(sourceOffset + segment);
  }
}

// scale must be 1 or 2; anything else draws nothing.
inline DrawResult drawXbm(const Target& t, int16_t xMove, int16_t yMove, int16_t width,
                          int16_t height, uint8_t scale, const uint8_t* xbm) {
  DrawResult result = {false, 0};
  if (t.buffer == nullptr || xbm == nullptr || width <= 0 || height <= 0) return result;
  if (scale != 1 && scale != 2) return result;
  const size_t stride = static_cast<size_t>((height + 7) / 8);
  for (int sx = 0; sx < width; sx++) {
    bool columnHasInk = false;
    const int firstRow = yMove + sx * scale;
    for (int sy = 0; sy < height; sy += 8) {
      const uint8_t count = static_cast<uint8_t>(height - sy < 8 ? height - sy : 8);
      uint8_t data = xbm[static_cast<size_t>(sx) * stride + static_cast<size_t>(sy / 8)];
      data &= topBitMask(count);
      if (data == 0) continue;
      columnHasInk = true;
      if (scale == 1) {
        blendRow(t, firstRow, xMove + sy, static_cast<uint16_t>(data) << 8, count);
      } else {
        const uint16_t pixels = doubleByte(data);
        const uint8_t scaled = static_cast<uint8_t>(count * 2);
        blendRow(t, firstRow, xMove + sy * 2, pixels, scaled);
        blendRow(t, firstRow + 1, xMove + sy * 2, pixels, scaled);
      }
    }
    if (columnHasInk) {
      result.hasInk = true;
      result.cursor = static_cast<int16_t>(sx * scale);
    }
  }
  return result;
}

}  // namespace epd::raster
