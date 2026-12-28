#include <initializer_list>
#include <string>

#include "file_codec.h"
#include "test_util.h"
#include "utf8.h"

using namespace zmora;

namespace {

const char* const kZh = "\xE4\xB8\xAD\xE6\x96\x87";  // two characters in UTF-8
const SystemCodec kNoCodec;

// The code units as UTF-16 bytes, byte order mark first.
std::string utf16(std::initializer_list<char16_t> units, bool big_endian) {
  std::string out;
  const auto put = [&](char16_t unit) {
    const char high = static_cast<char>(unit >> 8);
    const char low = static_cast<char>(unit & 0xFF);
    if (big_endian) {
      out.push_back(high);
      out.push_back(low);
    } else {
      out.push_back(low);
      out.push_back(high);
    }
  };
  put(0xFEFF);
  for (const char16_t unit : units) put(unit);
  return out;
}

}  // namespace

TEST_CASE(file_bytes_are_read_by_their_encoding) {
  FileText file = decode_file("", kNoCodec);
  CHECK(file.encoding == FileEncoding::Utf8);
  CHECK_EQ(file.text, "");

  file = decode_file(std::string("abc\r\n") + kZh, kNoCodec);
  CHECK(file.encoding == FileEncoding::Utf8);
  CHECK_EQ(file.text, std::string("abc\r\n") + kZh);

  file = decode_file(std::string("\xEF\xBB\xBF") + kZh, kNoCodec);
  CHECK(file.encoding == FileEncoding::Utf8Bom);
  CHECK_EQ(file.text, kZh);

  const std::string text = std::string("a") + kZh;
  file = decode_file(utf16({u'a', 0x4E2D, 0x6587}, false), kNoCodec);
  CHECK(file.encoding == FileEncoding::Utf16Le);
  CHECK_EQ(file.text, text);

  file = decode_file(utf16({u'a', 0x4E2D, 0x6587}, true), kNoCodec);
  CHECK(file.encoding == FileEncoding::Utf16Be);
  CHECK_EQ(file.text, text);

  // Past the basic plane: a surrogate pair is one character.
  file = decode_file(utf16({0xD83D, 0xDE00}, false), kNoCodec);
  CHECK_EQ(file.text, "\xF0\x9F\x98\x80");
  // A surrogate on its own is no character; neither is a trailing byte without a pair.
  file = decode_file(utf16({0xD83D, u'a'}, false) + "\x62", kNoCodec);
  CHECK_EQ(file.text, "\xEF\xBF\xBD" "a");

  // Bytes that are not UTF-8: the system code page. Without a decoder for it every
  // byte is its own character, so that nothing is lost.
  file = decode_file("\xD6\xD0\xCE\xC4", kNoCodec);
  CHECK(file.encoding == FileEncoding::System);
  CHECK_EQ(file.text, "\xC3\x96\xC3\x90\xC3\x8E\xC3\x84");

  const SystemCodec decoder = [](std::string_view bytes) {
    return bytes == std::string_view("\xD6\xD0\xCE\xC4") ? std::string(kZh) : std::string("?");
  };
  file = decode_file("\xD6\xD0\xCE\xC4", decoder);
  CHECK(file.encoding == FileEncoding::System);
  CHECK_EQ(file.text, kZh);
}

TEST_CASE(file_bytes_are_written_back_in_their_encoding) {
  CHECK_EQ(encode_file("abc", FileEncoding::Utf8, kNoCodec), "abc");
  CHECK_EQ(encode_file("abc", FileEncoding::Utf8Bom, kNoCodec), "\xEF\xBB\xBF" "abc");
  const std::string text = std::string("a") + kZh;
  CHECK_EQ(encode_file(text, FileEncoding::Utf16Le, kNoCodec), utf16({u'a', 0x4E2D, 0x6587}, false));
  CHECK_EQ(encode_file(text, FileEncoding::Utf16Be, kNoCodec), utf16({u'a', 0x4E2D, 0x6587}, true));
  CHECK_EQ(encode_file("\xF0\x9F\x98\x80", FileEncoding::Utf16Le, kNoCodec), utf16({0xD83D, 0xDE00}, false));
  // Without an encoder for the system code page, characters it cannot hold are lost.
  CHECK_EQ(encode_file("\xC3\x96\xC3\x90", FileEncoding::System, kNoCodec), "\xD6\xD0");
  CHECK_EQ(encode_file(kZh, FileEncoding::System, kNoCodec), "??");

  const SystemCodec encoder = [](std::string_view utf8) { return utf8 == std::string_view(kZh) ? std::string("\xD6\xD0\xCE\xC4") : std::string("?"); };
  CHECK_EQ(encode_file(kZh, FileEncoding::System, encoder), "\xD6\xD0\xCE\xC4");

  const std::string document = std::string("# Title\r\n\r\nBody ") + kZh + "\r\n";
  for (const FileEncoding encoding : {FileEncoding::Utf8, FileEncoding::Utf8Bom, FileEncoding::Utf16Le, FileEncoding::Utf16Be}) {
    const FileText back = decode_file(encode_file(document, encoding, kNoCodec), kNoCodec);
    CHECK(back.encoding == encoding);
    CHECK_EQ(back.text, document);
  }
}
