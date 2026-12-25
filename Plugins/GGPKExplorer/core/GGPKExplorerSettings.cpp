#include "GGPKExplorerSettings.h"
#include "SettingsFile.h"   // JsonValue

namespace GGPKExp {

void ReadUiSettings(const nlohmann::json& j, GGPKExplorerUiSettings& out) {
    const auto part = [&j](const char* key) {
        const auto it = j.find(key);
        return it != j.end() ? *it : nlohmann::json();
    };
    const nlohmann::json panel = part("animPanel");
    out.animPanel.collapsed = JsonValue(panel, "collapsed", out.animPanel.collapsed);
    out.animPanel.width = JsonValue(panel, "width", out.animPanel.width);
    out.animPanel.followModel = JsonValue(panel, "followModel", out.animPanel.followModel);
    // "playbackSpeed" is the key of versions up to 1.0.6: ten times the speed on the label.
    out.playbackSpeed = JsonValue(j, "playbackRate", JsonValue(j, "playbackSpeed", out.playbackSpeed * 10.0f) / 10.0f);
    out.statDescLanguage = JsonValue(j, "statDescLanguage", out.statDescLanguage);
    const nlohmann::json view = part("meshView");
    out.meshView.showGrid = JsonValue(view, "showGrid", out.meshView.showGrid);
    out.meshView.showBones = JsonValue(view, "showBones", out.meshView.showBones);

    if (out.animPanel.width < 120.0f)  out.animPanel.width = 120.0f;
    if (out.animPanel.width > 800.0f)  out.animPanel.width = 800.0f;
    if (out.playbackSpeed < 0.05f)     out.playbackSpeed = 0.05f;
    if (out.playbackSpeed > 2.5f)      out.playbackSpeed = 2.5f;
}

nlohmann::json UiSettingsToJson(const GGPKExplorerUiSettings& in) {
    nlohmann::json j;
    j["version"] = 1;
    j["animPanel"] = {
        {"collapsed",   in.animPanel.collapsed},
        {"width",       in.animPanel.width},
        {"followModel", in.animPanel.followModel},
    };
    j["playbackRate"] = in.playbackSpeed;
    j["statDescLanguage"] = in.statDescLanguage;
    j["meshView"] = {
        {"showGrid",     in.meshView.showGrid},
        {"showBones",    in.meshView.showBones},
    };

    return j;
}

} // namespace GGPKExp
