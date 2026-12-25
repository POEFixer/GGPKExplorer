#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace GGPKExp {

enum class TextEncoding { UTF8, UTF16LE, UTF16BE, ASCII, Binary };

TextEncoding DetectEncoding(const uint8_t* data, size_t size);

/// The data starts with a UTF-8 or UTF-16 byte order mark.
bool HasBom(const uint8_t* data, size_t size);

/// Without the byte order mark. Binary data comes back as it is.
std::string DecodeToUtf8(const uint8_t* data, size_t size, TextEncoding encoding);

/// The reverse of DecodeToUtf8, with the encoding's byte order mark when `hasBom`.
std::vector<uint8_t> EncodeFromUtf8(const std::string& utf8, TextEncoding encoding, bool hasBom = false);

/// The data is text through and through: decoding and encoding it gives the same bytes, and it
/// holds no control characters (no text file of the game does). A model or a sound that
/// DetectEncoding takes for UTF-16 fails; rewriting such a file would destroy it.
bool IsLosslessText(const uint8_t* data, size_t size, TextEncoding encoding);

} // namespace GGPKExp
