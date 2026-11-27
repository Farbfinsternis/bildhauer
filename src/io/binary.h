#pragma once

// Little-endian byte buffers shared by the file formats: a bounds-checked
// reader, a writer, run-length coding as Sculptris uses it, CRC-32, and
// whole-file reading and writing.

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <string>
#include <type_traits>
#include <vector>

#include "core/vec3.h"

namespace bh {

// Reads values from a buffer. Reading past the end yields zeros and clears
// ok(); callers check it once after a group of reads.
class Reader {
 public:
  explicit Reader(const std::vector<uint8_t>& d, size_t begin = 0, size_t end = SIZE_MAX)
      : d_(d), p_(begin), end_(std::min(end, d.size())) {}
  size_t pos() const { return p_; }
  void seek(size_t p) { p_ = p; }
  bool eof() const { return p_ >= end_; }
  bool ok() const { return ok_; }
  size_t remaining() const { return p_ < end_ ? end_ - p_ : 0; }

  bool has(size_t n) {
    if (remaining() < n) ok_ = false;
    return ok_;
  }
  uint8_t u8() {
    if (!has(1)) return 0;
    return d_[p_++];
  }
  int32_t i32() {
    int32_t v = 0;
    if (has(4)) { std::memcpy(&v, &d_[p_], 4); p_ += 4; }
    return v;
  }
  uint32_t u32() { return uint32_t(i32()); }
  float f32() {
    float v = 0;
    if (has(4)) { std::memcpy(&v, &d_[p_], 4); p_ += 4; }
    return v;
  }
  Vec3 vec3() {
    float x = f32(), y = f32(), z = f32();
    return {x, y, z};
  }
  // u32 length, then that many bytes.
  std::string str() {
    const uint32_t n = u32();
    if (!has(n)) return {};
    std::string s(reinterpret_cast<const char*>(&d_[p_]), n);
    p_ += n;
    return s;
  }
  std::vector<uint8_t> rest() {
    std::vector<uint8_t> r(d_.begin() + std::min(p_, end_), d_.begin() + end_);
    p_ = end_;
    return r;
  }
  // ReadBufferRLE (sc1-format.md "RLE"): literal and run segments alternate,
  // starting with a literal, each led by a u8 count; a run repeats the last
  // literal element. Elements are u8 or i32 as T says. False if the data
  // ends before `count` elements.
  template <class T>
  bool rle(std::vector<T>& dst, size_t count) {
    static_assert(sizeof(T) == 1 || sizeof(T) == 4);
    dst.assign(count, T{});
    size_t i = 0;
    T last{};
    bool literal = true;
    while (i < count && ok() && !eof()) {
      const int n = u8();
      for (int k = 0; k < n && i < count; ++k) {
        if (literal) last = sizeof(T) == 4 ? T(i32()) : T(u8());
        dst[i++] = last;
      }
      literal = !literal;
    }
    return ok() && i == count;
  }

 private:
  const std::vector<uint8_t>& d_;
  size_t p_ = 0;
  size_t end_ = 0;
  bool ok_ = true;
};

class Writer {
 public:
  explicit Writer(std::vector<uint8_t>& out) : o_(out) {}
  size_t size() const { return o_.size(); }
  void u8(uint8_t v) { o_.push_back(v); }
  void i32(int32_t v) { raw(&v, 4); }
  void u32(uint32_t v) { raw(&v, 4); }
  void f32(float v) { raw(&v, 4); }
  void vec3(const Vec3& v) { f32(v.x); f32(v.y); f32(v.z); }
  void str(const std::string& s) {
    u32(uint32_t(s.size()));
    raw(s.data(), s.size());
  }
  void raw(const void* p, size_t n) {
    auto b = static_cast<const uint8_t*>(p);
    o_.insert(o_.end(), b, b + n);
  }
  // Overwrites 4 bytes written earlier.
  void patchU32(size_t at, uint32_t v) { std::memcpy(&o_[at], &v, 4); }
  // WriteBufferRLE (sc1-format.md "RLE"): literal and run segments
  // alternate, starting with a literal, each led by a u8 count of at most
  // 255. A literal ends before an element equal to its predecessor, which
  // opens the run; the last element of the buffer stays in a literal. A run
  // ends at the first different element.
  template <class T>
  void rle(const std::vector<T>& a) {
    const size_t n = a.size();
    size_t i = 0;
    bool literal = true;
    while (i < n) {
      const size_t start = i;
      if (literal) {
        while (i < n && i - start < 255 && !(i > 0 && a[i] == a[i - 1] && i + 1 < n)) ++i;
        u8(uint8_t(i - start));
        for (size_t k = start; k < i; ++k) raw(&a[k], sizeof(T));
      } else {
        while (i < n && i - start < 255 && a[i] == a[i - 1]) ++i;
        u8(uint8_t(i - start));
      }
      literal = !literal;
    }
  }

 private:
  std::vector<uint8_t>& o_;
};

// CRC-32 (IEEE 802.3, as zlib and PNG compute it).
uint32_t crc32(const uint8_t* data, size_t size);

bool readBinaryFile(const std::string& path, std::vector<uint8_t>& out);
bool writeBinaryFile(const std::string& path, const std::vector<uint8_t>& data);
// Writes `path.tmp` first and then puts it in place of `path`, so a failed
// save leaves the previous file intact.
bool replaceBinaryFile(const std::string& path, const std::vector<uint8_t>& data, std::string* error);

}  // namespace bh
