#pragma once
#include <string>
#include <string_view>
#include <filesystem>

namespace GGPKExp::PathUtils {

// std::filesystem::path(std::string) would read the text in the ANSI code page.
std::filesystem::path FromUtf8(const std::string& utf8);

std::string WideToUtf8(std::wstring_view wide);
std::wstring Utf8ToWide(std::string_view utf8);

} // namespace GGPKExp::PathUtils
