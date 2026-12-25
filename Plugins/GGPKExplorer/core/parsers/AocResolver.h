#pragma once

#include "../Result.h"
#include "AocTypes.h"
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace GGPKExp { namespace Parsers {

// Reads an archive file by its path. A file the archive does not hold is Ok with no value set
// (`found` false); Fail is a file that is there and cannot be read.
struct AocFileBytes {
    bool                 found = false;
    std::vector<uint8_t> bytes;
};
using AocReadFile = std::function<Result<AocFileBytes>(const std::string& path)>;

// The skin mesh and skeleton of the .ao `leaf` (whose own path is `leafPath`): its own lines,
// and for a line it does not have the nearest parent's. A file may have several parents; they
// are followed in file order, each with its own parents first. The walk ends as soon as both
// are known.
//
// A parent is looked up as `<path>.ao`, then `<path>.aoc` (the other way round for an .aoc
// leaf: archives of the time before PoE2 1.0 hold both), then as written.
// "nothing" and "Metadata/Parent" are the roots every chain ends in; they name no model.
//
// A parent that is missing, unreadable or visited twice, and a chain deeper than 16, leaves a
// warning and the walk goes on without it.
AocModelRefs ResolveModelRefs(const AocFile& leaf, const std::string& leafPath,
                              const AocReadFile& readFile);

}} // namespace GGPKExp::Parsers
