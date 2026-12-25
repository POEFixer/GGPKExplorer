#pragma once

#include "../Result.h"
#include <cstdint>
#include <cstddef>
#include <string>
#include <vector>

namespace GGPKExp { namespace Parsers {

struct AocLine {
    enum class Kind {
        Empty,
        HeaderKV,     // `version N`, `extends "..."`, `abstract` (no value)
        BlockOpen,    // the block's name; its BraceOpen follows
        BraceOpen,    // "{"
        BlockClose,   // "}"
        Property,     // key = value
    };

    int         indent     = 0;      // leading tabs; four spaces count as one
    std::string key;                  // left of the '=', a header's word or a block's name
    std::string value;                // without its quotes; empty for a block's name and braces
    Kind        kind       = Kind::Empty;
    std::size_t lineNumber = 0;       // where it starts, from 1; a `{` with text behind it counts as two lines
};

// Splits an .ao file (.aoc before PoE2 1.0) into logical lines, in UTF-8 and without `//` and
// `/* */` comments. A value over several lines ('...', "...", `key =` above its value, `key = {`
// to its closing brace) becomes one line.
//
// Fails without a UTF-16LE byte order mark, on an odd number of bytes and on a line with an '='
// but no key, which it names.
Result<std::vector<AocLine>> TokenizeAoc(const uint8_t* bytes, std::size_t length);

}} // namespace GGPKExp::Parsers
