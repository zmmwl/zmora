#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>

namespace zmora {

enum class FileEncoding : unsigned char {
  Utf8,
  Utf8Bom,
  Utf16Le,  // with a byte order mark; UTF-16 without one is not told from other encodings
  Utf16Be,
  System,   // the legacy code page of the system: bytes that are not UTF-8
};

// Decodes bytes in the system code page to UTF-8 (`decoder`), and encodes back
// (`encoder`). Both may be null; see decode_file and encode_file.
using SystemCodec = std::function<std::string(std::string_view)>;

struct FileText {
  std::string text;        // UTF-8, line endings as in the file
  FileEncoding encoding;   // what the file is written in
};

// Reads a file's bytes: by its byte order mark, else as UTF-8 when it is that, else
// in the system code page. Without a decoder for that, bytes are read as Latin-1.
FileText decode_file(std::string_view bytes, const SystemCodec& decoder);

// Writes `text` back in `encoding`. Characters the system code page cannot hold, and
// have no encoder to say how, become '?'.
std::string encode_file(std::string_view text, FileEncoding encoding, const SystemCodec& encoder);

}  // namespace zmora
