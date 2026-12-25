#include "GgpkTreePicker.h"
#include "../FileRefPath.h"
#include "../InputTextString.h"
#include "../../ui/DialogWindow.h"
#include "../../core/GGPKManager.h"
#include <imgui.h>
#include <cfloat>
#include <chrono>

namespace GGPKExp {

void ArchiveFileList::Collect(const GGPKManager* manager, const std::vector<std::string>& extensions)
{
    if (extensions == m_extensions) return;
    Clear();
    if (!manager || extensions.empty()) return;

    m_extensions = extensions;
    m_future = std::async(std::launch::async, [this, manager, extensions]() {
        std::vector<const std::string*> files;
        manager->ForEachFile([&](const std::string& fullPath, int64_t /*size*/, void* /*nodePtr*/) {
            if (FileRefPath::MatchesAny(fullPath, extensions)) files.push_back(&fullPath);
            return !m_cancel.load(std::memory_order_relaxed);
        });
        return files;
    });
}

void ArchiveFileList::Clear()
{
    if (m_future.valid()) {
        m_cancel.store(true);
        m_future.wait();
        m_future = {};
    }
    m_cancel.store(false);
    m_extensions.clear();
    m_files.clear();
}

bool ArchiveFileList::Ready()
{
    if (m_future.valid()) {
        if (m_future.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return false;
        m_files = m_future.get();
    }
    return !m_extensions.empty();
}

void ArchivePathSearch::Search(const std::string& needle)
{
    if (needle == m_needle) return;
    if (!m_needle.empty() && needle.find(m_needle) != std::string::npos) {
        m_left.erase(m_left.begin(), m_left.begin() + static_cast<ptrdiff_t>(m_nextLeft));
        m_found.insert(m_found.end(), m_left.begin(), m_left.end());
        m_left = std::move(m_found);
    } else {
        m_left.clear();
        m_nextFile = 0;
    }
    m_nextLeft = 0;
    m_found.clear();
    m_needle = needle;
}

bool ArchivePathSearch::Run(const std::vector<const std::string*>& files, size_t limit, double milliseconds)
{
    if (m_needle.empty()) return true;
    const auto end = std::chrono::steady_clock::now() + std::chrono::duration<double, std::milli>(milliseconds);
    for (size_t seen = 1; m_found.size() < limit; ++seen) {
        const std::string* path = nullptr;
        if (m_nextLeft < m_left.size()) path = m_left[m_nextLeft++];
        else if (m_nextFile < files.size()) path = files[m_nextFile++];
        else break;
        if (FileRefPath::ContainsNoCase(*path, m_needle)) m_found.push_back(path);
        if (seen % 1024 == 0 && std::chrono::steady_clock::now() >= end) return false;
    }
    return true;
}

void GgpkTreePicker::Open(ArchiveFileList* files, std::function<void(const std::string&)> onSelect)
{
    Close();
    m_files = files;
    m_onSelect = std::move(onSelect);
    m_open = true;
}

void GgpkTreePicker::Close()
{
    m_files = nullptr;
    m_onSelect = nullptr;
    m_open = false;
    m_search.clear();
    m_filter.Clear();
}

// False while files are still being looked at.
bool GgpkTreePicker::UpdateFilter()
{
    if (m_search.empty() || ImGui::GetTime() - m_lastTypeTime >= 0.15) m_filter.Search(FileRefPath::LowerCopy(m_search));
    return m_filter.Run(m_files->Files());
}

void GgpkTreePicker::Render()
{
    if (!m_open) return;

    bool stayOpen = true;
    const std::string* chosen = nullptr;
    if (BeginDialogWindow("Browse GGPK", &stayOpen, 44.0f, 31.0f)) {
        ImGui::SetNextItemWidth(-FLT_MIN);
        if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
        if (InputTextStringWithHint("##search", "Filter by substring...", m_search)) m_lastTypeTime = ImGui::GetTime();

        const float footerH = ImGui::GetFrameHeightWithSpacing() + 8.0f;
        ImGui::BeginChild("##tree_files", ImVec2(0, -footerH), true);
        int shown = 0;
        bool searched = true;
        if (m_files->Ready()) {
            searched = UpdateFilter();
            const auto& files = m_filter.Needle().empty() ? m_files->Files() : m_filter.Found();
            shown = static_cast<int>(files.size());
            ImGuiListClipper clipper;
            clipper.Begin(shown);
            while (clipper.Step()) {
                for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
                    ImGui::PushID(i);
                    if (ImGui::Selectable(files[static_cast<size_t>(i)]->c_str())) chosen = files[static_cast<size_t>(i)];
                    ImGui::PopID();
                }
            }
        } else {
            ImGui::TextDisabled("Collecting the archive's files...");
        }
        ImGui::EndChild();

        if (ImGui::Button("Cancel")) stayOpen = false;
        ImGui::SameLine();
        ImGui::TextDisabled(searched ? "%d files" : "%d files, searching...", shown);
        EndDialogWindow();
    }

    if (chosen) {
        const auto onSelect = std::move(m_onSelect);
        const std::string path = *chosen;
        Close();
        if (onSelect) onSelect(path);
    } else if (!stayOpen) {
        Close();
    }
}

} // namespace GGPKExp
