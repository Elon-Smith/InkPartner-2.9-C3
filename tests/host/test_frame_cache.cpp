// Kept stock-page pictures: a picture is reused only for the same page and
// identity, inside its refresh slot, and only when the file is intact.
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "check.h"
#include "ui/frame_cache.h"

namespace {

constexpr size_t kBytes = 4736;

std::string cacheDir() {
  const std::string dir = check::path("build/host-tests/frame-cache");
  std::filesystem::remove_all(dir);
  std::filesystem::create_directories(dir);
  return dir;
}

std::vector<uint8_t> picture(uint8_t seed) {
  std::vector<uint8_t> v(kBytes);
  for (size_t i = 0; i < v.size(); ++i) v[i] = static_cast<uint8_t>(i * 7 + seed);
  return v;
}

bool white(const std::vector<uint8_t>& v) {
  for (uint8_t b : v) if (b != 0xff) return false;
  return true;
}

}  // namespace

TEST(frame_cache_reuses_a_picture_only_inside_its_slot) {
  const std::string dir = cacheDir();
  const auto shown = picture(3);
  CHECK(frame_cache::save(dir.c_str(), 2, 0xabcd, 1000, 2000, shown.data(), shown.size()));
  std::vector<uint8_t> out(kBytes, 0);
  uint32_t until = 0;
  CHECK(frame_cache::load(dir.c_str(), 2, 0xabcd, 1000, out.data(), out.size(), until));
  CHECK(out == shown && until == 2000);
  CHECK(frame_cache::load(dir.c_str(), 2, 0xabcd, 1999, out.data(), out.size(), until));
  // Due again, drawn in the future (clock set back), other identity or page.
  until = 0;
  CHECK(!frame_cache::load(dir.c_str(), 2, 0xabcd, 2000, out.data(), out.size(), until));
  CHECK(white(out) && until == 0);
  CHECK(!frame_cache::load(dir.c_str(), 2, 0xabcd, 999, out.data(), out.size(), until));
  CHECK(!frame_cache::load(dir.c_str(), 2, 0xabce, 1500, out.data(), out.size(), until));
  CHECK(!frame_cache::load(dir.c_str(), 3, 0xabcd, 1500, out.data(), out.size(), until));
  CHECK(!frame_cache::load(dir.c_str(), 2, 0xabcd, 1500, out.data(), out.size() - 1, until));
  // Each page has its own file.
  const auto list = picture(9);
  CHECK(frame_cache::save(dir.c_str(), 3, 0xabcd, 1000, 2000, list.data(), list.size()));
  CHECK(frame_cache::load(dir.c_str(), 2, 0xabcd, 1500, out.data(), out.size(), until) && out == shown);
  CHECK(frame_cache::load(dir.c_str(), 3, 0xabcd, 1500, out.data(), out.size(), until) && out == list);
  // A slot longer than four days is not trusted.
  CHECK(frame_cache::save(dir.c_str(), 2, 0xabcd, 1000, 1000 + 5 * 86400, shown.data(), shown.size()));
  CHECK(!frame_cache::load(dir.c_str(), 2, 0xabcd, 1500, out.data(), out.size(), until));
}

TEST(frame_cache_rejects_damaged_files) {
  const std::string dir = cacheDir();
  const auto shown = picture(5);
  std::vector<uint8_t> out(kBytes);
  uint32_t until = 0;
  CHECK(!frame_cache::load(dir.c_str(), 2, 1, 1500, out.data(), out.size(), until));  // none yet
  CHECK(white(out));
  CHECK(frame_cache::save(dir.c_str(), 2, 1, 1000, 2000, shown.data(), shown.size()));
  const std::string file = dir + "/page2.bin";
  const auto size = std::filesystem::file_size(file);
  {
    std::fstream f(file, std::ios::in | std::ios::out | std::ios::binary);
    f.seekp(static_cast<std::streamoff>(size - 10));
    f.put('\x00');
  }
  CHECK(!frame_cache::load(dir.c_str(), 2, 1, 1500, out.data(), out.size(), until));
  CHECK(white(out));
  std::filesystem::resize_file(file, size - 100);
  CHECK(!frame_cache::load(dir.c_str(), 2, 1, 1500, out.data(), out.size(), until));
  CHECK(white(out));
  // A missing directory fails the save without crashing.
  CHECK(!frame_cache::save((dir + "/missing").c_str(), 2, 1, 1000, 2000, shown.data(), shown.size()));
}
