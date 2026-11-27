#include "io/binary.h"

#include <array>
#include <filesystem>
#include <fstream>
#include <system_error>

namespace bh {

uint32_t crc32(const uint8_t* data, size_t size) {
  static const std::array<uint32_t, 256> table = [] {
    std::array<uint32_t, 256> t{};
    for (uint32_t i = 0; i < 256; ++i) {
      uint32_t c = i;
      for (int k = 0; k < 8; ++k) c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
      t[i] = c;
    }
    return t;
  }();
  uint32_t c = 0xFFFFFFFFu;
  for (size_t i = 0; i < size; ++i) c = table[(c ^ data[i]) & 0xFF] ^ (c >> 8);
  return c ^ 0xFFFFFFFFu;
}

bool readBinaryFile(const std::string& path, std::vector<uint8_t>& out) {
  std::ifstream in(path, std::ios::binary);
  if (!in) return false;
  out.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
  return true;
}

bool writeBinaryFile(const std::string& path, const std::vector<uint8_t>& data) {
  std::ofstream o(path, std::ios::binary);
  o.write(reinterpret_cast<const char*>(data.data()), std::streamsize(data.size()));
  o.close();
  return bool(o);
}

bool replaceBinaryFile(const std::string& path, const std::vector<uint8_t>& data, std::string* error) {
  const std::string temporary = path + ".tmp";
  if (!writeBinaryFile(temporary, data)) {
    std::error_code ignored;
    std::filesystem::remove(temporary, ignored);
    if (error) *error = "cannot write " + temporary;
    return false;
  }
  std::error_code ec;
  std::filesystem::rename(temporary, path, ec);  // replaces an existing file, also on Windows
  if (ec) {
    std::error_code ignored;
    std::filesystem::remove(temporary, ignored);
    if (error) *error = "cannot replace " + path + ": " + ec.message();
    return false;
  }
  return true;
}

}  // namespace bh
