#include "file_codec.h"

#include "utf8.h"

namespace zmora {

namespace {

constexpr char16_t kUtf16Bom = 0xFEFF;

std::u16string read_utf16(std::string_view bytes, bool big_endian) {
  std::u16string units;
  units.reserve(bytes.size() / 2);
  for (size_t i = 0; i + 1 < bytes.size(); i += 2) {
    const char16_t unit = static_cast<char16_t>((static_cast<unsigned char>(bytes[i]) << 8) | static_cast<unsigned char>(bytes[i + 1]));
    units.push_back(big_endian ? unit : static_cast<char16_t>((unit >> 8) | (unit << 8)));
  }
  if (!units.empty() && units.front() == kUtf16Bom) units.erase(units.begin());
  return units;
}

std::string write_utf16(std::string_view text, bool big_endian) {
  const std::u16string units = utf8_to_utf16(text);
  std::string out;
  out.reserve(2 * (units.size() + 1));
  const auto put = [&](char16_t unit) {
    if (big_endian) {
      out.push_back(static_cast<char>(unit >> 8));
      out.push_back(static_cast<char>(unit & 0xFF));
    } else {
      out.push_back(static_cast<char>(unit & 0xFF));
      out.push_back(static_cast<char>(unit >> 8));
    }
  };
  put(kUtf16Bom);
  for (const char16_t unit : units) put(unit);
  return out;
}

std::string_view strip(std::string_view bytes, size_t count) {
  return bytes.size() >= count ? bytes.substr(count) : std::string_view();
}

// What is left when nothing can tell how the bytes were encoded.
std::string latin1_to_utf8(std::string_view bytes) {
  std::string out;
  out.reserve(bytes.size());
  for (const unsigned char c : bytes) utf8_encode(c, out);
  return out;
}

std::string utf8_to_latin1(std::string_view text) {
  std::string out;
  out.reserve(text.size());
  size_t at = 0;
  while (at < text.size()) {
    size_t length = 0;
    const uint32_t cp = utf8_decode(text.substr(at), length);
    at += length == 0 ? 1 : length;
    out.push_back(cp < 0x100 ? static_cast<char>(cp) : '?');
  }
  return out;
}

}  // namespace

FileText decode_file(std::string_view bytes, const SystemCodec& decoder) {
  FileText out;
  out.encoding = FileEncoding::Utf8;
  if (bytes.size() >= 3 && bytes[0] == '\xEF' && bytes[1] == '\xBB' && bytes[2] == '\xBF') {
    out.encoding = FileEncoding::Utf8Bom;
    out.text = std::string(strip(bytes, 3));
  } else if (bytes.size() >= 2 && bytes[0] == '\xFF' && bytes[1] == '\xFE') {
    out.encoding = FileEncoding::Utf16Le;
    out.text = utf16_to_utf8(read_utf16(bytes, false));
  } else if (bytes.size() >= 2 && bytes[0] == '\xFE' && bytes[1] == '\xFF') {
    out.encoding = FileEncoding::Utf16Be;
    out.text = utf16_to_utf8(read_utf16(bytes, true));
  } else if (utf8_is_valid(bytes)) {
    out.text = std::string(bytes);
  } else {
    out.encoding = FileEncoding::System;
    out.text = decoder ? decoder(bytes) : latin1_to_utf8(bytes);
  }
  return out;
}

std::string encode_file(std::string_view text, FileEncoding encoding, const SystemCodec& encoder) {
  switch (encoding) {
    case FileEncoding::Utf8: return std::string(text);
    case FileEncoding::Utf8Bom: return "\xEF\xBB\xBF" + std::string(text);
    case FileEncoding::Utf16Le: return write_utf16(text, false);
    case FileEncoding::Utf16Be: return write_utf16(text, true);
    case FileEncoding::System: return encoder ? encoder(text) : utf8_to_latin1(text);
  }
  return std::string(text);
}

}  // namespace zmora
