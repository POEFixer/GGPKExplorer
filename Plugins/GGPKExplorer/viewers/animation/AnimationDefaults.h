#pragma once

#include <cstddef>
#include <string>
#include <vector>

namespace GGPKExp { namespace Animation {

// Equal, ASCII case ignored.
bool IEquals(const std::string& a, const char* b);

// `a` starts with `prefix`, ASCII case ignored.
bool IStartsWith(const std::string& a, const char* prefix);

// The clip to select first: one named "idle", else the first whose name starts with it, else 0.
// -1 when there is none.
std::size_t PickDefaultAnimIndex(const std::vector<std::string>& names);

}} // namespace GGPKExp::Animation
