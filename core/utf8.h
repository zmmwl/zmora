#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace zmora {

// Byte length of the UTF-8 sequence introduced by `lead` (1 for an invalid lead byte).
size_t utf8_seq_len(unsigned char lead);

// Decodes the code point at the start of `s`. `length` receives its byte count; malformed
// input yields U+FFFD and a length of 1 so callers can resynchronise one byte at a time.
uint32_t utf8_decode(std::string_view s, size_t& length);

void utf8_encode(uint32_t cp, std::string& out);
size_t utf8_encode_to(uint32_t cp, char* out);

size_t utf8_char_count(std::string_view s);
bool utf8_is_valid(std::string_view s);

// Start offset of the character containing byte `pos`.
size_t utf8_align(std::string_view s, size_t pos);
// Start offset of the character before an aligned `pos` (0 at the start of `s`).
size_t utf8_prev(std::string_view s, size_t pos);
// Start offset of the character after an aligned `pos`, clamped to s.size().
size_t utf8_next(std::string_view s, size_t pos);

// True for a scalar value that occupies two UTF-16 code units.
bool is_supplementary(uint32_t cp);

std::u16string utf8_to_utf16(std::string_view s);
std::string utf16_to_utf8(std::u16string_view s);
// Number of UTF-16 code units needed to represent `s`.
size_t utf16_length(std::string_view utf8);

bool is_ascii_space(char c);
bool is_ascii_alnum(char c);
char ascii_lower(char c);
bool iequals_ascii(std::string_view a, std::string_view b);

}  // namespace zmora
