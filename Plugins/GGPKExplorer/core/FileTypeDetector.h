#pragma once
#include <cstdint>
#include <algorithm>
#include <iterator>
#include <string>
#include <string_view>
#include <vector>

namespace GGPKExp {

enum class FileType : uint8_t {
    Directory, Text, Image, Dat, Audio, Video, Shader,
    Mesh, Terrain, TerrainMeta, MatTable, SkillTree,
    Aoc,
    Binary, Unknown
};

/// The extensions of the game's text files and shader sources: what the viewer shows as text and
/// what the search presets of those names read.
inline constexpr std::string_view kTextExtensions[] = {
    ".txt", ".json", ".xml", ".html", ".filter", ".lua", ".csv", ".atlas",
    ".ot", ".pet", ".trl", ".act", ".ai", ".amd", ".arm", ".cfg", ".env", ".epk",
    ".it", ".mat", ".mtd", ".properties", ".red", ".rs", ".tgr", ".tgt", ".ui",
    ".clt", ".tsi", ".tsx", ".idl", ".csd", ".otc", ".fxgraph", ".itc",
    ".dgr", ".atl", ".tmd", ".cht", ".ecf", ".dct", ".dlp", ".ddt", ".fgp",
    ".gft", ".toy", ".tst", ".gt", ".tmo", ".et", ".hideout",
};
inline constexpr std::string_view kShaderTextExtensions[] = { ".fx", ".hlsl", ".glsl", ".ffx" };

/// A filter "*.txt *.json ..." of extension lists and further masks, built at compile time.
template <size_t N>
struct FileMasks {
    char text[N] = {};
    size_t size = 0;

    template <typename... Lists>
    constexpr explicit FileMasks(std::string_view more, const Lists&... lists) {
        (AddAll(lists), ...);
        Add(more);
    }

private:
    constexpr void Add(std::string_view part) {
        if (size > 0) text[size++] = ' ';
        for (char c : part) text[size++] = c;   // too small an N does not compile
    }
    template <size_t Count>
    constexpr void AddAll(const std::string_view (&list)[Count]) {
        for (std::string_view extension : list) {
            Add("*");
            for (char c : extension) text[size++] = c;
        }
    }
};

inline FileType DetectFileType(const std::string& name) {
    auto dot = name.rfind('.');
    if (dot == std::string::npos) return FileType::Unknown;
    std::string ext = name.substr(dot);
    std::transform(ext.begin(), ext.end(), ext.begin(), ::tolower);
    auto isOneOf = [&ext](const auto& list) { return std::find(std::begin(list), std::end(list), ext) != std::end(list); };

    if (ext == ".dds" || ext == ".png" || ext == ".jpg" || ext == ".jpeg" ||
        ext == ".bmp" || ext == ".tga" || ext == ".hdr")
        return FileType::Image;

    if (ext == ".dat" || ext == ".datc64" || ext == ".datl64")
        return FileType::Dat;

    if (ext == ".ogg" || ext == ".wav" || ext == ".mp3" || ext == ".bank")
        return FileType::Audio;

    if (ext == ".bk2" || ext == ".mp4" || ext == ".usm")
        return FileType::Video;

    // Shaders, the compiled ones included
    if (isOneOf(kShaderTextExtensions) || ext == ".cso" || ext == ".sho")
        return FileType::Shader;

    // Skinned mesh: descriptor, data, skeleton
    if (ext == ".sm") return FileType::Mesh;
    if (ext == ".smd") return FileType::Mesh;
    if (ext == ".ast") return FileType::Mesh;

    if (ext == ".mtp") return FileType::TerrainMeta;

    if (ext == ".tdt") return FileType::Terrain;

    if (ext == ".psg") return FileType::SkillTree;

    // Animated object: a text file whose SkinMesh and skeleton the model view shows.
    // PoE2 1.0 moved the client blocks of the .aoc files into the .ao files.
    if (ext == ".ao" || ext == ".aoc") return FileType::Aoc;

    if (isOneOf(kTextExtensions)) return FileType::Text;

    return FileType::Binary;
}

inline const char* FileTypeToString(FileType type) {
    switch (type) {
    case FileType::Directory: return "Directory";
    case FileType::Text:      return "Text";
    case FileType::Image:     return "Image";
    case FileType::Dat:       return "DAT Table";
    case FileType::Audio:     return "Audio";
    case FileType::Video:     return "Video";
    case FileType::Shader:    return "Shader";
    case FileType::Mesh:        return "3D Mesh";
    case FileType::Terrain:     return "Terrain Data";
    case FileType::TerrainMeta: return "Terrain Metadata";
    case FileType::MatTable:    return "Material Table";
    case FileType::SkillTree:   return "Skill Tree";
    case FileType::Aoc:         return "Animated Object";
    case FileType::Binary:    return "Binary";
    default:                  return "Unknown";
    }
}

/// A guess: at most 5% null bytes in the first 8 KiB.
inline bool IsLikelyText(const std::vector<uint8_t>& data) {
    if (data.empty()) return false;
    size_t scanLen = std::min<size_t>(data.size(), 8192);
    size_t nullCount = 0;
    for (size_t i = 0; i < scanLen; ++i) {
        if (data[i] == 0) ++nullCount;
    }
    return (nullCount * 100 / scanLen) <= 5;
}

} // namespace GGPKExp
