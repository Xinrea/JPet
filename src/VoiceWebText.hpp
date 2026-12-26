#pragma once

#include <cstddef>
#include <string>
#include <string_view>

// Tiny internal byte/text helpers shared by the local web modules (fetch,
// search, DeepSeek): UTF-8 decode, encode and truncation plus hex digits. Each
// module keeps its own control-character, length and URL validation policy.
namespace Voice::WebText {

// Decodes the scalar value at pos and advances pos past it. Rejects stray
// continuation bytes, overlong forms, surrogates, values above U+10FFFF and
// truncated sequences.
inline bool NextCodePoint(std::string_view s, size_t& pos, unsigned& cp) {
  if (pos >= s.size()) return false;
  const auto c = static_cast<unsigned char>(s[pos++]);
  if (c < 0x80) { cp = c; return true; }
  unsigned count, minimum;
  if (c >= 0xc2 && c <= 0xdf) { count = 1; cp = c & 31; minimum = 0x80; }
  else if (c >= 0xe0 && c <= 0xef) { count = 2; cp = c & 15; minimum = 0x800; }
  else if (c >= 0xf0 && c <= 0xf4) { count = 3; cp = c & 7; minimum = 0x10000; }
  else return false;
  if (count > s.size() - pos) return false;
  while (count--) {
    const auto next = static_cast<unsigned char>(s[pos++]);
    if ((next & 0xc0) != 0x80) return false;
    cp = (cp << 6) | (next & 63);
  }
  return cp >= minimum && cp <= 0x10ffff && !(cp >= 0xd800 && cp <= 0xdfff);
}

// Counts Unicode scalar values; leaves count unchanged when invalid.
inline bool CodePointCount(std::string_view s, size_t& count) {
  size_t n = 0;
  for (size_t i = 0; i < s.size(); ++n) {
    unsigned cp = 0;
    if (!NextCodePoint(s, i, cp)) return false;
  }
  count = n;
  return true;
}

inline bool ValidUtf8(std::string_view s) {
  size_t count = 0;
  return CodePointCount(s, count);
}

// Value of a hexadecimal digit, or -1 for any other byte.
inline int Hex(unsigned char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

// Writes one scalar value as UTF-8; callers replace disallowed values first.
inline void AppendUtf8(std::string& out, unsigned cp) {
  if (cp < 0x80) out += static_cast<char>(cp);
  else if (cp < 0x800) {
    out += static_cast<char>(0xc0 | (cp >> 6)); out += static_cast<char>(0x80 | (cp & 63));
  } else if (cp < 0x10000) {
    out += static_cast<char>(0xe0 | (cp >> 12)); out += static_cast<char>(0x80 | ((cp >> 6) & 63));
    out += static_cast<char>(0x80 | (cp & 63));
  } else {
    out += static_cast<char>(0xf0 | (cp >> 18)); out += static_cast<char>(0x80 | ((cp >> 12) & 63));
    out += static_cast<char>(0x80 | ((cp >> 6) & 63)); out += static_cast<char>(0x80 | (cp & 63));
  }
}

// Largest prefix length <= limit that does not end inside a UTF-8 sequence.
inline size_t Utf8PrefixLength(std::string_view s, size_t limit) {
  if (limit >= s.size()) return s.size();
  while (limit > 0 && (static_cast<unsigned char>(s[limit]) & 0xc0) == 0x80) --limit;
  return limit;
}

}  // namespace Voice::WebText
