#pragma once

#include <string>
#include <vector>
#include <cstdint>

namespace GGPKExp {

// The text of a stat_descriptions.csd format string: FormatStat("{0:+d} to [Armour]", {10}) is
// "+10 to Armour".
//   {0} {1:d}          the value in decimal
//   {0:+d} {0:+}       with a '+' unless it is negative
//   {} {:+d} {:d}      the next value in order, from 0 (a placeholder with an index does not count)
//   [Word]             Word
//   [Key|Display]      Display
// A placeholder without a value is dropped.
std::string FormatStat(const std::string& fmt, const std::vector<int32_t>& values);

} // namespace GGPKExp
