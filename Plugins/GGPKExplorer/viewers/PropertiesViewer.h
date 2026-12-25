#pragma once
#include "../core/FileTypeDetector.h"
#include <imgui.h>
#include <string>
#include <cstdint>
#include <cstdio>

namespace GGPKExp {

struct FileProperties {
    std::string name;
    std::string fullPath;
    int64_t uncompressedSize = 0;
    FileType type = FileType::Unknown;
};

inline void RenderPropertiesViewer(const FileProperties& props) {
    if (ImGui::BeginTable("##Props", 2, ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_RowBg)) {
        ImGui::TableSetupColumn("Property", ImGuiTableColumnFlags_WidthFixed, 150.0f);
        ImGui::TableSetupColumn("Value", ImGuiTableColumnFlags_WidthStretch);

        auto row = [](const char* label, const char* value) {
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            ImGui::TextDisabled("%s", label);
            ImGui::TableSetColumnIndex(1);
            ImGui::TextWrapped("%s", value);
        };

        row("File Name", props.name.c_str());
        row("Full Path", props.fullPath.c_str());

        char sizeBuf[128];
        if (props.uncompressedSize >= 1024 * 1024)
            snprintf(sizeBuf, sizeof(sizeBuf), "%lld bytes (%.2f MB)",
                     (long long)props.uncompressedSize,
                     props.uncompressedSize / (1024.0 * 1024.0));
        else if (props.uncompressedSize >= 1024)
            snprintf(sizeBuf, sizeof(sizeBuf), "%lld bytes (%.2f KB)",
                     (long long)props.uncompressedSize,
                     props.uncompressedSize / 1024.0);
        else
            snprintf(sizeBuf, sizeof(sizeBuf), "%lld bytes", (long long)props.uncompressedSize);
        row("Size", sizeBuf);

        row("File Type", FileTypeToString(props.type));

        ImGui::EndTable();
    }

    ImGui::Spacing();
    if (ImGui::Button("Copy Path"))
        ImGui::SetClipboardText(props.fullPath.c_str());
    ImGui::SameLine();
    if (ImGui::Button("Copy Name"))
        ImGui::SetClipboardText(props.name.c_str());
}

} // namespace GGPKExp
