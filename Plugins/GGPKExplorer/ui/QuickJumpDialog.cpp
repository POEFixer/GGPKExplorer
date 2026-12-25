#include "QuickJumpDialog.h"
#include "QuickMatch.h"
#include "UiText.h"
#include <utility>

namespace GGPKExp {

static constexpr const char* kPopup = "##QuickJump";

void QuickJumpDialog::Open() {
    m_openRequested = true;
    m_text[0] = '\0';
    m_results.clear();
    m_selected = 0;
    m_searchAt = 0.0;
    m_openFirst = false;
    m_needsFocus = true;
    Search({});
}

void QuickJumpDialog::Hide() {
    m_openRequested = false;
    m_shown = false;
    Search({});
}

void QuickJumpDialog::Stop() {
    Hide();
    if (!m_worker.joinable()) return;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_quit = true;
    }
    m_wake.notify_one();
    m_worker.join();
    m_quit = false;
}

void QuickJumpDialog::Search(const std::string& query) {
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_query = AsciiLowered(query);
        m_answer.clear();
        m_answerReady = false;
        ++m_wanted;
    }
    m_searching = m_tree && !query.empty();
    if (!m_searching) return;
    if (!m_worker.joinable()) {
        try {
            m_worker = std::thread(&QuickJumpDialog::Worker, this);
        } catch (...) {
            m_searching = false;
            return;
        }
    }
    m_wake.notify_one();
}

void QuickJumpDialog::Worker() {
    std::unique_lock<std::mutex> lock(m_mutex);
    while (true) {
        m_wake.wait(lock, [this] { return m_quit || (m_answered != m_wanted && !m_query.empty()); });
        if (m_quit) return;
        const uint32_t mine = m_wanted;
        const std::string query = m_query;
        m_answered = mine;
        m_walking = true;
        lock.unlock();

        std::vector<std::string> found;
        try {
            BestMatches<std::string> best(kResults);
            m_tree->ForEachFileUnder("", [&](const std::string& path, const std::string&, int64_t, void*) {
                if (m_wanted.load(std::memory_order_relaxed) != mine) return false;
                const int score = QuickMatchScore(path, query);
                if (best.Wants(score)) best.Add(score, path);
                return true;
            });
            found = best.Take();
        } catch (...) {
            found.clear();
        }

        lock.lock();
        m_walking = false;
        if (m_wanted == mine) {
            m_answer = std::move(found);
            m_answerReady = true;
        }
    }
}

bool QuickJumpDialog::TakeResults() {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!m_answerReady) return false;
    m_results = std::move(m_answer);
    m_answer.clear();
    m_answerReady = false;
    return true;
}

void QuickJumpDialog::Render() {
    if (m_openRequested) {
        m_openRequested = false;
        m_shown = true;
        ImGui::OpenPopup(kPopup);
    }
    if (!m_shown) return;

    const float em = ImGui::GetFontSize();
    const ImVec2 page = ImGui::GetWindowPos();
    const ImVec2 pageSize = ImGui::GetWindowSize();
    ImGui::SetNextWindowPos(ImVec2(page.x + pageSize.x * 0.5f, page.y + pageSize.y * 0.5f), ImGuiCond_Appearing,
                            ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(em * 34.0f, em * 26.0f), ImGuiCond_Always);
    if (!ImGui::BeginPopup(kPopup)) {   // closed by a click beside it
        Hide();
        return;
    }

    int chosen = -1;
    if (TakeResults()) {
        m_searching = false;
        m_selected = 0;
        if (std::exchange(m_openFirst, false) && !m_results.empty()) chosen = 0;
    }

    ImGui::TextUnformatted(I18n::Tr("quick_jump_title"));
    if (m_needsFocus) {
        ImGui::SetKeyboardFocusHere();
        m_needsFocus = false;
    }
    ImGui::SetNextItemWidth(-1);
    if (ImGui::InputTextWithHint("##QJInput", I18n::Tr("quick_jump_hint"), m_text, sizeof(m_text))) {
        m_searchAt = ImGui::GetTime() + kTypingPause;
        m_openFirst = false;
    }
    const bool enter = ImGui::IsKeyPressed(ImGuiKey_Enter, false) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false);
    if (m_searchAt > 0.0 && (enter || ImGui::GetTime() >= m_searchAt)) {
        m_searchAt = 0.0;
        if (m_text[0] == '\0') m_results.clear();
        Search(m_text);
    }

    const int count = static_cast<int>(m_results.size());
    const bool down = ImGui::IsKeyPressed(ImGuiKey_DownArrow);
    const bool up = ImGui::IsKeyPressed(ImGuiKey_UpArrow);
    if (down && m_selected + 1 < count) ++m_selected;
    if (up && m_selected > 0) --m_selected;
    if (enter && m_searching) m_openFirst = true;
    else if (enter && m_selected < count) chosen = m_selected;

    ImGui::Separator();
    ImGui::BeginChild("##QJResults", ImVec2(0, 0), ImGuiChildFlags_None);
    for (int i = 0; i < count; ++i) {
        const std::string& path = m_results[static_cast<size_t>(i)];
        const size_t slash = path.rfind('/');
        ImGui::PushID(i);
        if (ImGui::Selectable("##QJSel", i == m_selected)) chosen = i;
        ImGui::SameLine(0, 0);
        ImGui::TextUnformatted(path.c_str() + (slash == std::string::npos ? 0 : slash + 1));
        ImGui::SameLine();
        ImGui::TextDisabled("(%s)", path.c_str());
        ImGui::PopID();
        if (i == m_selected && (down || up)) ImGui::SetScrollHereY(0.5f);
    }
    if (count == 0) {
        const bool waiting = m_searching || m_searchAt > 0.0;
        ImGui::TextDisabled("%s", m_text[0] == '\0' ? I18n::Tr("quick_jump_start_typing")
                                  : waiting         ? I18n::Tr("search_searching")
                                                    : I18n::Tr("quick_jump_no_results"));
    }
    ImGui::EndChild();

    const std::string target = chosen >= 0 ? m_results[static_cast<size_t>(chosen)] : std::string();
    if (!target.empty() || ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
        ImGui::CloseCurrentPopup();
        Hide();
    }
    ImGui::EndPopup();
    if (!target.empty() && m_onNavigate) m_onNavigate(target);
}

} // namespace GGPKExp
