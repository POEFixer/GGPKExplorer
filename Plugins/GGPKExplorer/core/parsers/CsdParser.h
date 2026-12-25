#pragma once

#include <string>
#include <unordered_map>
#include <vector>
#include <cstdint>

namespace GGPKExp { namespace Parsers {

// Format strings of one language by stat id, e.g.
// "base_physical_damage_reduction_rating" -> "{0:+d} to [Armour]".
using CsdFormatMap = std::unordered_map<std::string, std::string>;

// By language name exactly as it stands after `lang "..."` in the .csd file ("French",
// "Traditional Chinese", ...); "English" is the untagged default block.
using CsdMultiLangFormatMap = std::unordered_map<std::string, CsdFormatMap>;

// Parses one .csd file (UTF-16LE or UTF-8) and merges it into `out`: a stat id described again
// replaces the earlier format. `outIncludes` collects the paths of its `include "..."` lines.
void ParseCsdMultiLang(const uint8_t* data,
                       size_t size,
                       CsdMultiLangFormatMap& out,
                       std::vector<std::string>& outIncludes);

}} // namespace GGPKExp::Parsers
