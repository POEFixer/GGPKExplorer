#pragma once

#include "AocTokenizer.h"
#include "AocTypes.h"
#include <vector>

namespace GGPKExp { namespace Parsers {

// Takes the parents and the model lines out of a tokenized .ao file.
//
// Blocks nest: since PoE2 1.0 the client blocks (SkinMesh, ClientAnimationController, ...)
// stand inside `client { }`, before it they stood at the top level. Both are read; every
// other block is stepped over with its braces balanced. Broken blocks never fail the file:
// what was read before and after them counts, `warning` says where it broke.
//
// Parents are not followed: AocResolver does that.
AocFile ParseAoc(const std::vector<AocLine>& lines);

}} // namespace GGPKExp::Parsers
