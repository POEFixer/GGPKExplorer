#pragma once

#include "../lib/json.hpp"

#include <string>

namespace GGPKExp {

// Of the model view (MeshViewer), which writes into the plugin's copy.
struct AnimationPanelState {
    bool  collapsed   = false;
    float width       = 280.0f;   // pixels, when expanded
    bool  followModel = false;    // the camera's target follows the middle of the model's bones
};

// Toggles of the model view, kept when another model is opened.
struct MeshViewSettings {
    bool showGrid     = false;
    bool showBones    = false;
};

struct GGPKExplorerUiSettings {
    AnimationPanelState animPanel{};
    float               playbackSpeed = 1.0f;    // 1 = the clip's own speed
    MeshViewSettings    meshView{};
    // Stat texts of the skill tree view (PsgViewer): a language name as the .csd files spell it
    // ("Russian", "Traditional Chinese"); "English" is their untagged block and the fallback.
    std::string         statDescLanguage = "English";
};

// As they are kept in config/ui.json. Reading leaves a value that is missing or of the wrong kind
// as it is in `out`.
nlohmann::json UiSettingsToJson(const GGPKExplorerUiSettings& in);
void ReadUiSettings(const nlohmann::json& j, GGPKExplorerUiSettings& out);

} // namespace GGPKExp
