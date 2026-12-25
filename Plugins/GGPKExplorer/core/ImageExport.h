#pragma once
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace GGPKExp::ImageExport {

// Writes RGBA8 pixels as PNG. False on failure, with *err when given. Encoded in memory first:
// stb_image_write's own file writer opens ANSI paths.
bool RgbaToPng(const uint8_t* pixels, int width, int height, int strideBytes,
               const std::filesystem::path& out, std::string* err);

// The largest mip of a DDS file's first image, as PNG.
bool DdsBytesToPng(const std::vector<uint8_t>& ddsBytes,
                   const std::filesystem::path& out, std::string* err);

// The same into memory. Thread-safe: Save As converts on several threads.
bool DdsBytesToPngBytes(const std::vector<uint8_t>& ddsBytes, std::vector<uint8_t>& png, std::string* err);

} // namespace GGPKExp::ImageExport
