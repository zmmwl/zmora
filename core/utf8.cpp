#include "utf8.h"

namespace zmora {

namespace {
inline bool is_continuation(unsigned char c) { return (c & 0xC0) == 0x80; }
constexpr uint32_t kReplacement = 0xFFFD;
}  // namespace

size_t utf8_seq_len(unsigned char lead) {
  if (lead < 0x80) return 1;
  if ((lead & 0xE0) == 0xC0) return 2;
  if ((lead & 0xF0) == 0xE0) return 3;
  if ((lead & 0xF8) == 0xF0) return 4;
  return 1;
}

uint32_t utf8_decode(std::string_view s, size_t& length) {
  if (s.empty()) {
    length = 0;
    return 0;
  }
  const unsigned char lead = static_cast<unsigned char>(s[0]);
  const size_t n = utf8_seq_len(lead);
  if (n == 1) {
    length = 1;
    return lead < 0x80 ? lead : kReplacement;
  }
  if (s.size() < n) {
    length = 1;
    return kReplacement;
  }
  uint32_t cp = lead & (0xFFu >> (n + 1));
  for (size_t i = 1; i < n; ++i) {
    const unsigned char c = static_cast<unsigned char>(s[i]);
    if (!is_continuation(c)) {
      length = 1;
      return kReplacement;
    }
    cp = (cp << 6) | (c & 0x3F);
  }
  static const uint32_t kMin[5] = {0, 0, 0x80, 0x800, 0x10000};
  if (cp < kMin[n] || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) {
    length = 1;
    return kReplacement;
  }
  length = n;
  return cp;
}

size_t utf8_encode_to(uint32_t cp, char* out) {
  if (cp < 0x80) {
    out[0] = static_cast<char>(cp);
    return 1;
  }
  if (cp < 0x800) {
    out[0] = static_cast<char>(0xC0 | (cp >> 6));
    out[1] = static_cast<char>(0x80 | (cp & 0x3F));
    return 2;
  }
  if (cp < 0x10000) {
    out[0] = static_cast<char>(0xE0 | (cp >> 12));
    out[1] = static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
    out[2] = static_cast<char>(0x80 | (cp & 0x3F));
    return 3;
  }
  out[0] = static_cast<char>(0xF0 | (cp >> 18));
  out[1] = static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
  out[2] = static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
  out[3] = static_cast<char>(0x80 | (cp & 0x3F));
  return 4;
}

void utf8_encode(uint32_t cp, std::string& out) {
  char buf[4];
  out.append(buf, utf8_encode_to(cp, buf));
}

size_t utf8_char_count(std::string_view s) {
  size_t count = 0;
  size_t i = 0;
  while (i < s.size()) {
    size_t len = 0;
    utf8_decode(s.substr(i), len);
    i += len == 0 ? 1 : len;
    ++count;
  }
  return count;
}

bool utf8_is_valid(std::string_view s) {
  size_t i = 0;
  while (i < s.size()) {
    const unsigned char lead = static_cast<unsigned char>(s[i]);
    if (lead >= 0x80 && lead < 0xC2) return false;
    if (lead > 0xF4) return false;
    size_t len = 0;
    const uint32_t cp = utf8_decode(s.substr(i), len);
    if (cp == kReplacement && lead != 0xEF) return false;
    if (len == 1 && lead >= 0x80) return false;
    i += len;
  }
  return true;
}

size_t utf8_align(std::string_view s, size_t pos) {
  if (pos >= s.size()) return s.size();
  while (pos > 0 && is_continuation(static_cast<unsigned char>(s[pos]))) --pos;
  return pos;
}

size_t utf8_prev(std::string_view s, size_t pos) {
  if (pos == 0) return 0;
  size_t p = pos - 1;
  while (p > 0 && is_continuation(static_cast<unsigned char>(s[p]))) --p;
  return p;
}

size_t utf8_next(std::string_view s, size_t pos) {
  if (pos >= s.size()) return s.size();
  pos += utf8_seq_len(static_cast<unsigned char>(s[pos]));
  return pos < s.size() ? pos : s.size();
}

bool is_supplementary(uint32_t cp) { return cp > 0xFFFF; }

std::u16string utf8_to_utf16(std::string_view s) {
  std::u16string out;
  out.reserve(s.size());
  size_t i = 0;
  while (i < s.size()) {
    size_t len = 0;
    const uint32_t cp = utf8_decode(s.substr(i), len);
    i += len == 0 ? 1 : len;
    if (cp <= 0xFFFF) {
      out.push_back(static_cast<char16_t>(cp));
    } else {
      const uint32_t v = cp - 0x10000;
      out.push_back(static_cast<char16_t>(0xD800 + (v >> 10)));
      out.push_back(static_cast<char16_t>(0xDC00 + (v & 0x3FF)));
    }
  }
  return out;
}

std::string utf16_to_utf8(std::u16string_view s) {
  std::string out;
  out.reserve(s.size());
  for (size_t i = 0; i < s.size(); ++i) {
    uint32_t cp = s[i];
    if (cp >= 0xD800 && cp <= 0xDBFF && i + 1 < s.size() && s[i + 1] >= 0xDC00 && s[i + 1] <= 0xDFFF) {
      cp = 0x10000 + ((cp - 0xD800) << 10) + (s[i + 1] - 0xDC00);
      ++i;
    } else if (cp >= 0xD800 && cp <= 0xDFFF) {
      cp = kReplacement;
    }
    utf8_encode(cp, out);
  }
  return out;
}

size_t utf16_length(std::string_view utf8) {
  size_t units = 0;
  size_t i = 0;
  while (i < utf8.size()) {
    size_t len = 0;
    const uint32_t cp = utf8_decode(utf8.substr(i), len);
    i += len == 0 ? 1 : len;
    units += cp > 0xFFFF ? 2 : 1;
  }
  return units;
}

bool is_ascii_space(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v'; }

bool is_ascii_alnum(char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }

char ascii_lower(char c) { return (c >= 'A' && c <= 'Z') ? static_cast<char>(c + 32) : c; }

bool iequals_ascii(std::string_view a, std::string_view b) {
  if (a.size() != b.size()) return false;
  for (size_t i = 0; i < a.size(); ++i) {
    if (ascii_lower(a[i]) != ascii_lower(b[i])) return false;
  }
  return true;
}

}  // namespace zmora
