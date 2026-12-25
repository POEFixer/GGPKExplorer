#include "TextEncoding.h"
#include <algorithm>
#include <Windows.h>

namespace GGPKExp {

TextEncoding DetectEncoding(const uint8_t* data, size_t size) {
    if (!data || size == 0)
        return TextEncoding::Binary;

    if (size >= 3 && data[0] == 0xEF && data[1] == 0xBB && data[2] == 0xBF)
        return TextEncoding::UTF8;

    if (size >= 2 && data[0] == 0xFF && data[1] == 0xFE)
        return TextEncoding::UTF16LE;

    if (size >= 2 && data[0] == 0xFE && data[1] == 0xFF)
        return TextEncoding::UTF16BE;

    // UTF-16 without a BOM (common in the game's .csd/.tsi/.clt files): in mostly ASCII text every
    // other byte is null, the odd ones in little endian, the even ones in big endian.
    if (size >= 8) {
        int samples = static_cast<int>(std::min<size_t>(size, 4096)) & ~1;
        int nullAtOdd = 0;
        int nullAtEven = 0;
        int totalPairs = samples / 2;

        for (int i = 0; i < samples; i += 2) {
            if (data[i] == 0) nullAtEven++;
            if (data[i + 1] == 0) nullAtOdd++;
        }

        if (nullAtOdd > totalPairs / 2 && nullAtEven < totalPairs / 10)
            return TextEncoding::UTF16LE;

        if (nullAtEven > totalPairs / 2 && nullAtOdd < totalPairs / 10)
            return TextEncoding::UTF16BE;
    }

    // The first 8 KiB decide: a null byte means binary, a byte from 0x80 up UTF-8.
    bool hasNull = false;
    bool hasHighByte = false;
    size_t checkLen = std::min<size_t>(size, 8192);
    for (size_t i = 0; i < checkLen; ++i) {
        if (data[i] == 0) { hasNull = true; break; }
        if (data[i] >= 0x80) hasHighByte = true;
    }

    if (hasNull)
        return TextEncoding::Binary;

    if (!hasHighByte)
        return TextEncoding::ASCII;

    return TextEncoding::UTF8;
}

bool HasBom(const uint8_t* data, size_t size) {
    if (size >= 3 && data[0] == 0xEF && data[1] == 0xBB && data[2] == 0xBF) return true;
    return size >= 2 && ((data[0] == 0xFF && data[1] == 0xFE) || (data[0] == 0xFE && data[1] == 0xFF));
}

std::string DecodeToUtf8(const uint8_t* data, size_t size, TextEncoding encoding) {
    if (!data || size == 0)
        return {};

    switch (encoding) {
    case TextEncoding::UTF8: {
        size_t offset = 0;
        if (size >= 3 && data[0] == 0xEF && data[1] == 0xBB && data[2] == 0xBF)
            offset = 3;
        return std::string(reinterpret_cast<const char*>(data + offset), size - offset);
    }

    case TextEncoding::ASCII:
        return std::string(reinterpret_cast<const char*>(data), size);

    case TextEncoding::UTF16LE: {
        size_t offset = 0;
        if (size >= 2 && data[0] == 0xFF && data[1] == 0xFE)
            offset = 2;

        const wchar_t* wstr = reinterpret_cast<const wchar_t*>(data + offset);
        int wlen = static_cast<int>((size - offset) / sizeof(wchar_t));
        if (wlen <= 0)
            return {};

        int needed = WideCharToMultiByte(CP_UTF8, 0, wstr, wlen, nullptr, 0, nullptr, nullptr);
        if (needed <= 0)
            return {};

        std::string result(static_cast<size_t>(needed), '\0');
        WideCharToMultiByte(CP_UTF8, 0, wstr, wlen, result.data(), needed, nullptr, nullptr);
        return result;
    }

    case TextEncoding::UTF16BE: {
        size_t offset = 0;
        if (size >= 2 && data[0] == 0xFE && data[1] == 0xFF)
            offset = 2;

        size_t byteCount = size - offset;
        size_t wcharCount = byteCount / 2;
        if (wcharCount == 0)
            return {};

        std::wstring leStr(wcharCount, L'\0');
        const uint8_t* src = data + offset;
        for (size_t i = 0; i < wcharCount; ++i) {
            leStr[i] = static_cast<wchar_t>(
                (static_cast<uint16_t>(src[i * 2]) << 8) | src[i * 2 + 1]);
        }

        int needed = WideCharToMultiByte(CP_UTF8, 0, leStr.c_str(),
                                          static_cast<int>(wcharCount),
                                          nullptr, 0, nullptr, nullptr);
        if (needed <= 0)
            return {};

        std::string result(static_cast<size_t>(needed), '\0');
        WideCharToMultiByte(CP_UTF8, 0, leStr.c_str(),
                            static_cast<int>(wcharCount),
                            result.data(), needed, nullptr, nullptr);
        return result;
    }

    case TextEncoding::Binary:
    default:
        return std::string(reinterpret_cast<const char*>(data), size);
    }
}

std::vector<uint8_t> EncodeFromUtf8(const std::string& utf8, TextEncoding encoding, bool hasBom) {
    const bool littleEndian = encoding == TextEncoding::UTF16LE;
    if (!littleEndian && encoding != TextEncoding::UTF16BE) {
        std::vector<uint8_t> result;
        if (hasBom && encoding == TextEncoding::UTF8) result = { 0xEF, 0xBB, 0xBF };
        result.insert(result.end(), utf8.begin(), utf8.end());
        return result;
    }

    std::wstring wide;
    if (!utf8.empty()) {
        const int units = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
        wide.resize(static_cast<size_t>((std::max)(units, 0)));
        MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), wide.data(), units);
    }
    if (hasBom) wide.insert(wide.begin(), L'\xFEFF');

    std::vector<uint8_t> result(wide.size() * 2);
    for (size_t i = 0; i < wide.size(); ++i) {
        const auto low = static_cast<uint8_t>(wide[i] & 0xFF), high = static_cast<uint8_t>(wide[i] >> 8);
        result[i * 2] = littleEndian ? low : high;
        result[i * 2 + 1] = littleEndian ? high : low;
    }
    return result;
}

bool IsLosslessText(const uint8_t* data, size_t size, TextEncoding encoding) {
    auto isControl = [](unsigned c) { return c < 0x20 && c != '\t' && c != '\n' && c != '\r' && c != '\v' && c != '\f'; };
    switch (encoding) {
    case TextEncoding::UTF8:
    case TextEncoding::ASCII:
        return std::none_of(data, data + size, isControl);
    case TextEncoding::UTF16LE:
    case TextEncoding::UTF16BE: {
        if (size % 2 != 0) return false;
        const size_t lowByte = encoding == TextEncoding::UTF16LE ? 0 : 1;
        bool highBefore = false;   // the first half of a surrogate pair stands before this unit
        for (size_t i = 0; i < size; i += 2) {
            const unsigned unit = data[i + lowByte] | static_cast<unsigned>(data[i + 1 - lowByte]) << 8;
            const bool isLow = unit >= 0xDC00 && unit < 0xE000;
            if (isLow != highBefore || isControl(unit)) return false;
            highBefore = unit >= 0xD800 && unit < 0xDC00;
        }
        return !highBefore;
    }
    default:
        return false;
    }
}

} // namespace GGPKExp
