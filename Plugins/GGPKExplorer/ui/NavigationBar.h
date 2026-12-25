#pragma once
#include "NavHistory.h"
#include <functional>
#include <string>

namespace GGPKExp {

/// The row with Back, Forward and the breadcrumb of the entry that is shown.
class NavigationBar {
public:
    /// Asked to go somewhere; Arrive follows once it is really shown.
    using NavigateCallback = std::function<void(const std::string& path, NavHistory::Step step)>;
    void SetOnNavigate(NavigateCallback cb) { m_onNavigate = std::move(cb); }

    void Arrive(const std::string& path, NavHistory::Step step) { m_history.Arrive(path, step); }
    void GoBack() { Go(m_history.PeekBack(), NavHistory::Step::Back); }
    void GoForward() { Go(m_history.PeekForward(), NavHistory::Step::Forward); }
    void Clear() { m_history.Clear(); }
    void Render();

private:
    void Go(const std::string* path, NavHistory::Step step);
    void RenderBreadcrumb(const std::string& path);

    NavigateCallback m_onNavigate;
    NavHistory m_history;
};

} // namespace GGPKExp
