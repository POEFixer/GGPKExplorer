#pragma once
// Button and menu labels with a FontAwesome 6 icon, for the DAT viewer. GGPKExplorer::RenderMainContent
// probes every font atlas of the host for the glyphs.
#include "../../../../POEFixer/imgui/IconsFontAwesome6.h"
#include <string>

namespace GGPKExp {

// The plain label when the atlas has no icons.
inline std::string IconLabel(bool fa6Available, const char* icon, const char* label) {
    if (!label) label = "";
    if (fa6Available && icon && icon[0])
        return std::string(icon) + " " + label;
    return std::string(label);
}

// Only codepoints that older fa-solid-900.ttf builds have too: the probe tests just ICON_FA_PEN, and
// newer glyphs (file-arrow-up / -down U+f574 / U+f56d, magnifying-glass-location U+f689) can be
// missing from a font that has it.
constexpr const char* kIconImport    = ICON_FA_UPLOAD;                     // U+f093
constexpr const char* kIconExport    = ICON_FA_DOWNLOAD;                   // U+f019
constexpr const char* kIconSave      = ICON_FA_FLOPPY_DISK;                // U+f0c7
constexpr const char* kIconEdit      = ICON_FA_PEN;                        // U+f304
constexpr const char* kIconCopy      = ICON_FA_COPY;                       // U+f0c5
constexpr const char* kIconPaste     = ICON_FA_PASTE;                      // U+f0ea
constexpr const char* kIconClear     = ICON_FA_ERASER;                     // U+f12d
constexpr const char* kIconNavigate  = ICON_FA_ARROW_UP_RIGHT_FROM_SQUARE; // U+f08e
constexpr const char* kIconRevert    = ICON_FA_ROTATE_LEFT;                // U+f2ea
constexpr const char* kIconRowJson   = ICON_FA_CODE;                       // U+f121
constexpr const char* kIconFindRef   = ICON_FA_MAGNIFYING_GLASS;           // U+f002
constexpr const char* kIconClose     = ICON_FA_XMARK;                      // U+f00d
constexpr const char* kIconBrowse    = ICON_FA_FOLDER_OPEN;                // U+f07c
constexpr const char* kIconAdd       = ICON_FA_PLUS;                       // U+002b
constexpr const char* kIconDelete    = ICON_FA_TRASH;                      // U+f1f8
constexpr const char* kIconWarn      = ICON_FA_TRIANGLE_EXCLAMATION;       // U+f071
constexpr const char* kIconOk        = ICON_FA_CHECK;                      // U+f00c

} // namespace GGPKExp
