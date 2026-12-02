#include "kit/kit.h"

#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

#include "epd/canvas.h"
#include "qrcodegen.h"
#include "weather/weather_parse.h"

namespace kit {
namespace {

Diag gDiag;

constexpr uint32_t kLocalOffset = 8 * 3600;  // Mainland China, as cal::localDate

// ------------------------------------------------------------------ pixels
// Canvas layout: byte (x * 16 + y / 8), bit 0x80 >> (y % 8), 0 = black, where
// x is our column and y our row (epd/canvas.h names them the other way round).
void put(epd::Canvas& c, int x, int y, bool black) {
  if (x < 0 || y < 0 || x >= kScreenW || y >= kScreenH) return;
  uint8_t& byte = c.buffer()[x * (kScreenH / 8) + y / 8];
  const uint8_t bit = static_cast<uint8_t>(0x80 >> (y % 8));
  byte = black ? static_cast<uint8_t>(byte & ~bit) : static_cast<uint8_t>(byte | bit);
}
bool get(const epd::Canvas& c, int x, int y) {
  if (x < 0 || y < 0 || x >= kScreenW || y >= kScreenH) return false;
  return !(c.buffer()[x * (kScreenH / 8) + y / 8] & (0x80 >> (y % 8)));
}

struct Clip {
  int x0, y0, x1, y1;  // exclusive end
  bool inside(int x, int y) const { return x >= x0 && x < x1 && y >= y0 && y < y1; }
};

// ------------------------------------------------------------------ fonts
struct FontSpec {
  const char* file;
  uint8_t size;       // glyph columns and rows in the file
  uint8_t scale;
  uint16_t maxCode;   // codes above are missing
  uint8_t gap;        // extra pixels after proportional glyphs (unscaled)
};
FontSpec spec(Font f) {
  switch (f) {
    case Font::Small12: return {"font12", 12, 1, 0xffff, 0};
    case Font::Medium24: return {"font12", 12, 2, 0xffff, 0};
    case Font::Large36: return {"font12", 12, 3, 0xffff, 0};
    case Font::Tiny10: return {"font10", 10, 1, 0xff, 0};
    case Font::Num32: return {"font32", 32, 1, 0xff, 2};
    case Font::Num60: return {"font60", 60, 1, 0xff, 3};
    case Font::Num70: return {"font70", 70, 1, 0xff, 4};
  }
  return {"font12", 12, 1, 0xffff, 0};
}

bool isSpace(uint32_t code) { return code == ' ' || code == 0x3000 || code == 0xa0; }

// One glyph ready to draw: `bits` column-major (file fonts) or row-major
// (generated fonts), plus its pen advance in screen pixels.
struct Glyph {
  bool found = false;
  bool ink = false;
  int advance = 0;
  int height = 0;
};

class FontReader {
public:
  FontReader(const epd::Canvas& canvas, const Style& style) : style_(style) {
    if (!style.custom) {
      spec_ = spec(style.font);
      char path[96];
      snprintf(path, sizeof(path), "%s/%s", canvas.fontRoot(), spec_.file);
      file_ = fopen(path, "rb");
      stride_ = (spec_.size + 7) / 8;
    }
  }
  ~FontReader() { if (file_) fclose(file_); }
  FontReader(const FontReader&) = delete;
  FontReader& operator=(const FontReader&) = delete;

  int height() const { return style_.custom ? style_.custom->height : spec_.size * spec_.scale; }
  bool usesFile() const { return !style_.custom; }
  bool hasEllipsisGlyph() const {
    if (style_.custom) return find(0x2026) != nullptr;
    return spec_.maxCode > 0xff;
  }

  // Loads `code`; afterwards draw() paints it.
  Glyph load(uint32_t code) {
    Glyph g;
    g.height = height();
    current_ = nullptr;
    if (style_.custom) {
      const BitmapGlyph* bg = code <= 0xffff ? find(static_cast<uint16_t>(code)) : nullptr;
      if (bg) {
        g.found = true;
        g.ink = true;
        g.advance = bg->advance;
        current_ = bg;
      } else if (isSpace(code)) {
        g.found = true;
        g.advance = style_.custom->spaceAdvance;
      }
      return g;
    }
    const int scale = spec_.scale;
    if (isSpace(code)) {
      g.found = true;
      g.advance = (code == 0x3000 ? spec_.size : spec_.size / 3) * scale;
      return g;
    }
    if (!file_ || code > spec_.maxCode) return g;
    const size_t bytes = static_cast<size_t>(stride_) * spec_.size;
    if (fseek(file_, static_cast<long>(code * bytes), SEEK_SET) != 0 || fread(buf_, 1, bytes, file_) != bytes)
      return g;
    int last = -1;
    for (int col = 0; col < spec_.size; ++col)
      for (int b = 0; b < stride_; ++b)
        if (buf_[col * stride_ + b]) last = col;
    if (last < 0) return g;
    g.found = true;
    g.ink = true;
    // As epd::Canvas: CJK (code >= 0xff) fixed width, Latin up to its last inked column.
    const int width = code >= 0xff ? spec_.size : last + 1 + spec_.gap;
    g.advance = width * scale;
    return g;
  }

  void draw(epd::Canvas& c, int x, int y, const Clip& clip, bool black) const {
    if (style_.custom) {
      if (!current_) return;
      const int rowBytes = (current_->width + 7) / 8;
      const uint8_t* bits = style_.custom->bits + current_->offset;
      for (int r = 0; r < style_.custom->height; ++r)
        for (int col = 0; col < current_->width; ++col)
          if (bits[r * rowBytes + col / 8] & (0x80 >> (col % 8)) && clip.inside(x + col, y + r))
            put(c, x + col, y + r, black);
      return;
    }
    const int scale = spec_.scale;
    for (int col = 0; col < spec_.size; ++col)
      for (int row = 0; row < spec_.size; ++row) {
        if (!(buf_[col * stride_ + row / 8] & (0x80 >> (row % 8)))) continue;
        for (int dx = 0; dx < scale; ++dx)
          for (int dy = 0; dy < scale; ++dy) {
            const int px = x + col * scale + dx, py = y + row * scale + dy;
            if (clip.inside(px, py)) put(c, px, py, black);
          }
      }
  }

private:
  const BitmapGlyph* find(uint16_t code) const {
    const BitmapFont* f = style_.custom;
    int lo = 0, hi = static_cast<int>(f->count) - 1;
    while (lo <= hi) {
      const int mid = (lo + hi) / 2;
      if (f->glyphs[mid].code == code) return &f->glyphs[mid];
      if (f->glyphs[mid].code < code) lo = mid + 1; else hi = mid - 1;
    }
    return nullptr;
  }

  const Style& style_;
  FontSpec spec_{};
  FILE* file_ = nullptr;
  int stride_ = 0;
  uint8_t buf_[630];  // largest file glyph: 70 columns x 9 bytes
  const BitmapGlyph* current_ = nullptr;
};

// ------------------------------------------------------------------ UTF-8
std::vector<uint32_t> decode(const char* s, int& invalid) {
  std::vector<uint32_t> out;
  invalid = 0;
  if (!s) return out;
  const auto* p = reinterpret_cast<const uint8_t*>(s);
  while (*p) {
    uint32_t code = 0;
    int extra = 0;
    if (*p < 0x80) { code = *p; }
    else if ((*p & 0xe0) == 0xc0) { code = *p & 0x1f; extra = 1; }
    else if ((*p & 0xf0) == 0xe0) { code = *p & 0x0f; extra = 2; }
    else if ((*p & 0xf8) == 0xf0) { code = *p & 0x07; extra = 3; }
    else { ++p; ++invalid; continue; }
    ++p;
    bool ok = true;
    for (int i = 0; i < extra; ++i, ++p) {
      if ((*p & 0xc0) != 0x80) { ok = false; break; }
      code = (code << 6) | (*p & 0x3f);
    }
    if (!ok) { ++invalid; continue; }
    out.push_back(code);
  }
  return out;
}

void appendUtf8(char* out, size_t size, uint32_t code) {
  char buf[5] = {};
  if (code < 0x80) buf[0] = static_cast<char>(code);
  else if (code < 0x800) { buf[0] = static_cast<char>(0xc0 | code >> 6); buf[1] = static_cast<char>(0x80 | (code & 0x3f)); }
  else if (code < 0x10000) {
    buf[0] = static_cast<char>(0xe0 | code >> 12); buf[1] = static_cast<char>(0x80 | ((code >> 6) & 0x3f));
    buf[2] = static_cast<char>(0x80 | (code & 0x3f));
  } else {
    buf[0] = static_cast<char>(0xf0 | code >> 18); buf[1] = static_cast<char>(0x80 | ((code >> 12) & 0x3f));
    buf[2] = static_cast<char>(0x80 | ((code >> 6) & 0x3f)); buf[3] = static_cast<char>(0x80 | (code & 0x3f));
  }
  const size_t used = strlen(out);
  if (used + strlen(buf) < size) strcat(out, buf);
}

void noteMissing(uint32_t code) {
  ++gDiag.missing;
  appendUtf8(gDiag.missingText, sizeof(gDiag.missingText), code);
}

bool breakable(uint32_t code) { return code == ' '; }
bool wordChar(uint32_t code) {
  return (code >= '0' && code <= '9') || (code >= 'A' && code <= 'Z') || (code >= 'a' && code <= 'z');
}

struct Laid {
  uint32_t code;
  Glyph glyph;
};
struct Line {
  size_t begin, end;  // indices into the laid-out characters
  int width;
};

}  // namespace

const Diag& diag() { return gDiag; }
void resetDiag() { gDiag = Diag{}; }
void markBatteryTouched() { gDiag.batteryTouched = true; }

// ------------------------------------------------------------------ Screen
Screen::Screen(epd::Canvas& canvas) : canvas_(canvas) {}

void Screen::clear() { canvas_.clear(); }
void Screen::pixel(int x, int y, bool black) { put(canvas_, x, y, black); }

void Screen::fill(Rect r, bool black) {
  for (int x = r.x; x < r.right(); ++x)
    for (int y = r.y; y < r.bottom(); ++y) put(canvas_, x, y, black);
}

void Screen::frame(Rect r, int t) {
  if (t < 1) t = 1;
  fill({r.x, r.y, r.w, t});
  fill({r.x, r.bottom() - t, r.w, t});
  fill({r.x, r.y, t, r.h});
  fill({r.right() - t, r.y, t, r.h});
}

void Screen::hline(int x0, int x1, int y, int t) {
  if (x1 < x0) { const int s = x0; x0 = x1; x1 = s; }
  fill({x0, y, x1 - x0 + 1, t < 1 ? 1 : t});
}
void Screen::vline(int x, int y0, int y1, int t) {
  if (y1 < y0) { const int s = y0; y0 = y1; y1 = s; }
  fill({x, y0, t < 1 ? 1 : t, y1 - y0 + 1});
}

void Screen::line(int x0, int y0, int x1, int y1) {
  const int dx = abs(x1 - x0), dy = -abs(y1 - y0);
  const int sx = x0 < x1 ? 1 : -1, sy = y0 < y1 ? 1 : -1;
  int err = dx + dy;
  for (int guard = 0; guard < 2000; ++guard) {
    put(canvas_, x0, y0, true);
    if (x0 == x1 && y0 == y1) break;
    const int e2 = 2 * err;
    if (e2 >= dy) { err += dy; x0 += sx; }
    if (e2 <= dx) { err += dx; y0 += sy; }
  }
}

void Screen::invert(Rect r) {
  for (int x = r.x; x < r.right(); ++x)
    for (int y = r.y; y < r.bottom(); ++y)
      if (x >= 0 && y >= 0 && x < kScreenW && y < kScreenH) put(canvas_, x, y, !get(canvas_, x, y));
}

int Screen::lineHeight(const Style& style) const {
  FontReader f(canvas_, style);
  return f.height();
}

int Screen::textWidth(const char* utf8, const Style& style) const {
  FontReader f(canvas_, style);
  int invalid = 0, width = 0;
  for (uint32_t code : decode(utf8, invalid)) {
    if (code == '\n') break;
    const Glyph g = f.load(code);
    width += g.found ? g.advance : f.height() * 3 / 4;
  }
  return width;
}

TextFit Screen::text(Rect box, const char* utf8, const Style& style) {
  TextFit fit;
  FontReader font(canvas_, style);
  const int height = font.height();
  int invalid = 0;
  const std::vector<uint32_t> codes = decode(utf8, invalid);
  const int missingBox = height * 3 / 4;

  // Measure every character once.
  std::vector<Laid> laid;
  laid.reserve(codes.size());
  for (uint32_t code : codes) {
    Laid l{code, {}};
    if (code != '\n') {
      l.glyph = font.load(code);
      if (!l.glyph.found) {
        l.glyph.advance = missingBox;
        ++fit.missing;
        noteMissing(code);
      }
    }
    laid.push_back(l);
  }
  fit.missing += invalid;
  gDiag.missing += invalid;

  // Greedy wrap: break at the box edge, at a space inside a Latin word run,
  // and at '\n'.
  std::vector<Line> lines;
  size_t start = 0;
  int width = 0;
  for (size_t i = 0; i < laid.size(); ++i) {
    if (laid[i].code == '\n') {
      lines.push_back({start, i, width});
      start = i + 1; width = 0;
      continue;
    }
    const int adv = laid[i].glyph.advance;
    if (width + adv > box.w && i > start) {
      size_t cut = i;
      if (wordChar(laid[i].code)) {
        for (size_t j = i; j > start + 1; --j)
          if (breakable(laid[j - 1].code)) { cut = j; break; }
        if (!(cut < i)) cut = i;
      }
      size_t end = cut;
      while (end > start && breakable(laid[end - 1].code)) --end;
      int w = 0;
      for (size_t j = start; j < end; ++j) w += laid[j].glyph.advance;
      lines.push_back({start, end, w});
      start = cut;
      while (start < laid.size() && breakable(laid[start].code)) ++start;
      width = 0;
      for (size_t j = start; j < i; ++j) width += laid[j].glyph.advance;
      if (start > i) { i = start - 1; continue; }
    }
    width += adv;
  }
  if (start < laid.size() || lines.empty()) {
    int w = 0;
    for (size_t j = start; j < laid.size(); ++j) w += laid[j].glyph.advance;
    lines.push_back({start, laid.size(), w});
  }

  int capacity = box.h >= height ? (box.h + style.lineGap) / (height + style.lineGap) : 1;
  if (box.h < height) fit.truncated = true;
  if (style.maxLines > 0 && style.maxLines < capacity) capacity = style.maxLines;
  if (capacity < 1) capacity = 1;
  if (static_cast<int>(lines.size()) > capacity) {
    fit.truncated = true;
    lines.resize(capacity);
  }
  for (const Line& l : lines) if (l.width > box.w) fit.truncated = true;

  // Ellipsis on the last line when cut.
  std::vector<Laid> ellipsis;
  if (fit.truncated && style.ellipsis && !lines.empty()) {
    if (font.hasEllipsisGlyph()) ellipsis.push_back({0x2026, font.load(0x2026)});
    else for (int k = 0; k < 3; ++k) ellipsis.push_back({'.', font.load('.')});
    int ew = 0;
    for (const Laid& e : ellipsis) ew += e.glyph.advance;
    Line& last = lines.back();
    while (last.end > last.begin && last.width + ew > box.w) {
      --last.end;
      last.width -= laid[last.end].glyph.advance;
    }
    last.width += ew;
  }

  const int count = static_cast<int>(lines.size());
  const int total = count * height + (count - 1) * style.lineGap;
  int y = box.y;
  if (style.valign == VAlign::Middle) y = box.y + (box.h - total) / 2;
  else if (style.valign == VAlign::Bottom) y = box.y + box.h - total;
  const Clip clip{box.x < 0 ? 0 : box.x, box.y < 0 ? 0 : box.y,
                  box.right() > kScreenW ? kScreenW : box.right(), box.bottom() > kScreenH ? kScreenH : box.bottom()};
  const bool black = !style.white;

  for (int n = 0; n < count; ++n) {
    const Line& l = lines[n];
    const int lineWidth = l.width;
    int x = box.x;
    if (style.align == Align::Center) x = box.x + (box.w - lineWidth) / 2;
    else if (style.align == Align::Right) x = box.right() - lineWidth;
    if (x < box.x) x = box.x;
    auto paint = [&](const Laid& item) {
      if (item.glyph.found) {
        if (item.glyph.ink) {
          font.load(item.code);
          font.draw(canvas_, x, y, clip, black);
        }
      } else {
        // Missing character: a hollow box, visible in previews.
        const int bw = missingBox - 2, bh = height - 2;
        for (int i = 0; i < bw; ++i) {
          if (clip.inside(x + 1 + i, y + 1)) put(canvas_, x + 1 + i, y + 1, black);
          if (clip.inside(x + 1 + i, y + bh)) put(canvas_, x + 1 + i, y + bh, black);
        }
        for (int j = 0; j < bh; ++j) {
          if (clip.inside(x + 1, y + 1 + j)) put(canvas_, x + 1, y + 1 + j, black);
          if (clip.inside(x + bw, y + 1 + j)) put(canvas_, x + bw, y + 1 + j, black);
        }
      }
      x += item.glyph.advance;
    };
    for (size_t i = l.begin; i < l.end; ++i) paint(laid[i]);
    if (n == count - 1) for (const Laid& e : ellipsis) paint(e);
    if (lineWidth > fit.width) fit.width = lineWidth;
    y += height + style.lineGap;
  }
  fit.lines = count;
  if (fit.truncated) ++gDiag.overflow;
  fit.fits = !fit.truncated && fit.missing == 0;
  return fit;
}

void Screen::image(int x, int y, const Image& img) {
  if (!img.bits) return;
  const int rowBytes = (img.w + 7) / 8;
  for (int r = 0; r < img.h; ++r)
    for (int col = 0; col < img.w; ++col)
      put(canvas_, x + col, y + r, img.bits[r * rowBytes + col / 8] & (0x80 >> (col % 8)));
}

bool Screen::qr(int x, int y, const char* text, int module, int* size) {
  static uint8_t scratch[qrcodegen_BUFFER_LEN_FOR_VERSION(10)];
  static uint8_t code[qrcodegen_BUFFER_LEN_FOR_VERSION(10)];
  if (size) *size = 0;
  if (!text || !*text || module < 1) return false;
  if (!qrcodegen_encodeText(text, scratch, code, qrcodegen_Ecc_MEDIUM, 1, 10, qrcodegen_Mask_AUTO, true))
    return false;
  const int modules = qrcodegen_getSize(code);
  const int pixels = modules * module;
  if (x < 0 || y < 0 || x + pixels > kScreenW || y + pixels > kScreenH) return false;
  // White quiet zone of two modules where the screen allows it.
  fill({x - 2 * module, y - 2 * module, pixels + 4 * module, pixels + 4 * module}, false);
  for (int my = 0; my < modules; ++my)
    for (int mx = 0; mx < modules; ++mx)
      if (qrcodegen_getModule(code, mx, my)) fill({x + mx * module, y + my * module, module, module});
  if (size) *size = pixels;
  return true;
}

// ------------------------------------------------------------------ context & dates
Context makeContext(uint32_t now, const char* screen) {
  Context c;
  c.now = now;
  c.date = cal::localDate(now);
  const uint32_t seconds = (now + kLocalOffset) % 86400;
  c.hour = static_cast<int>(seconds / 3600);
  c.minute = static_cast<int>(seconds % 3600 / 60);
  weather::LunarParts parts;
  if (weather::lunarParts(cal::isoDate(c.date), parts)) {
    c.lunarYear = parts.year; c.lunarMonth = parts.month; c.lunarDay = parts.day; c.lunarLeap = parts.leap;
  }
  if (screen) c.screen = screen;
  return c;
}

int todayNumber(const Context& ctx) { return cal::daysFromCivil(ctx.date.year, ctx.date.month, ctx.date.day); }

int daysUntil(const Context& ctx, int year, int month, int day) {
  return cal::daysFromCivil(year, month, day) - todayNumber(ctx);
}

int daysSince(const Context& ctx, int year, int month, int day) { return -daysUntil(ctx, year, month, day); }

int daysUntilAnnual(const Context& ctx, int month, int day) {
  for (int year = ctx.date.year; year <= ctx.date.year + 1; ++year) {
    int d = day;
    if (month == 2 && day == 29 && cal::daysInMonth(year, 2) == 28) d = 28;
    const int left = daysUntil(ctx, year, month, d);
    if (left >= 0) return left;
  }
  return 0;
}

int daysUntilLunarAnnual(const Context& ctx, int lunarMonth, int lunarDay) {
  if (lunarMonth < 1 || lunarMonth > 12 || lunarDay < 1 || lunarDay > 30) return -1;
  const int today = todayNumber(ctx);
  weather::LunarParts p, next;
  for (int offset = 0; offset <= 400; ++offset) {
    if (!weather::lunarParts(cal::isoDate(cal::civilFromDays(today + offset)), p)) return -1;
    if (p.leap || p.month != lunarMonth) continue;
    if (p.day == lunarDay) return offset;
    // A day 30 that this lunar month does not have counts on its last day (29).
    if (lunarDay == 30 && p.day == 29 &&
        weather::lunarParts(cal::isoDate(cal::civilFromDays(today + offset + 1)), next) && next.day == 1)
      return offset;
  }
  return -1;
}

int dailyIndex(const Context& ctx, int count) {
  if (count <= 0) return 0;
  const int n = todayNumber(ctx) % count;
  return n < 0 ? n + count : n;
}

const char* weekdayName(const Context& ctx) {
  static const char* const names[] = {"星期日", "星期一", "星期二", "星期三", "星期四", "星期五", "星期六"};
  return names[(ctx.date.weekday % 7 + 7) % 7];
}

std::string lunarText(const Context& ctx) {
  if (!ctx.lunarMonth) return "";
  return weather::lunarMonthDay({ctx.lunarYear, ctx.lunarMonth, ctx.lunarDay, ctx.lunarLeap});
}

std::string dateText(const Context& ctx) { return str("%d月%d日", ctx.date.month, ctx.date.day); }

std::string str(const char* format, ...) {
  char buf[256];
  va_list args;
  va_start(args, format);
  vsnprintf(buf, sizeof(buf), format, args);
  va_end(args);
  return buf;
}

// ------------------------------------------------------------------ refresh
uint32_t nextRefresh(const Refresh& refresh, uint32_t now) {
  const uint32_t seconds = (now + kLocalOffset) % 86400;
  const uint32_t midnight = now - seconds;  // start of today, local
  uint32_t next = midnight + 86400 + 5;
  if (refresh.kind == Refresh::Kind::EveryMinutes) {
    uint32_t minutes = refresh.minutes < 30 ? 30 : refresh.minutes > 1440 ? 1440 : refresh.minutes;
    const uint32_t step = minutes * 60;
    const uint32_t boundary = (seconds / step + 1) * step;
    if (boundary < 86400) next = midnight + boundary + 5;
  } else if (refresh.kind == Refresh::Kind::AtHours) {
    const uint32_t mask = refresh.hours & 0xffffff;
    bool found = false;
    for (uint32_t h = 0; h < 24 && !found; ++h)
      if ((mask & (1u << h)) && h * 3600 > seconds) { next = midnight + h * 3600 + 5; found = true; }
    for (uint32_t h = 0; h < 24 && !found; ++h)
      if (mask & (1u << h)) { next = midnight + 86400 + h * 3600 + 5; found = true; }
  }
  if (next < now + 60) next = now + 1800;
  return next;
}

}  // namespace kit
