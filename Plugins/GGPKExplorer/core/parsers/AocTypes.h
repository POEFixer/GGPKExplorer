#pragma once

#include <string>
#include <vector>

namespace GGPKExp { namespace Parsers {

// What the model view needs of one .ao file (.aoc in archives of the time before PoE2 1.0,
// the same text): its parents and the model lines of its own blocks.
//
// `hasSkin` / `hasSkeleton` say that the file has the line at all: a file that sets it to an
// empty text overrides its parents, a file without it inherits.
struct AocFile {
    std::vector<std::string> parents;       // every `extends "..."`, in file order
    bool                     hasSkin = false;
    std::string              skinPath;      // SkinMesh: skin (the .sm, possibly without the extension)
    bool                     hasSkeleton = false;
    std::string              skeletonPath;  // ClientAnimationController: skeleton (the .ast)
    std::string              warning;       // the block structure is broken; empty = it is not
};

// The model an .ao names once its parents are followed. Empty paths when nothing names one.
struct AocModelRefs {
    std::string              skinPath;
    std::string              skeletonPath;
    std::vector<std::string> warnings;      // a missing or unreadable parent, broken blocks
};

}} // namespace GGPKExp::Parsers
