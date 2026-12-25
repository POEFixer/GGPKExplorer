#pragma once
#include "../core/SearchTypes.h"
#include "ResultRows.h"
#include "UiText.h"     // SizeText, translated texts
#include <string>
#include <vector>
#include <functional>

namespace GGPKExp {

class SearchResultsPanel {
public:
    using NavigateCallback = std::function<void(const std::string& path, int line, bool isDatRow)>;

    void SetOnNavigate(NavigateCallback cb) { m_onNavigate = std::move(cb); }

    void ShowSearchResults(SearchResult result);
    // `stopped`: the job was cancelled, the files not listed are unchanged.
    void ShowReplaceLog(std::vector<ReplaceResult> results, bool stopped);
    void Clear();

    // The height the user wants (0 while closed), and the least it can have.
    float GetHeight() const;
    static float HeaderHeight();
    // `height`: what the page can give, at most GetHeight().
    void Render(float height);

private:
    NavigateCallback m_onNavigate;
    bool m_visible = false;
    bool m_collapsed = false;
    float m_height = 0.0f;   // set by the splitter, in pixels; 0 = the default

    enum class Mode { None, FileSearch, ContentSearch, ReplaceLog };
    Mode m_mode = Mode::None;
    SearchResult m_result;
    ResultRows m_rows;       // ContentSearch: a header per file, its matches while it is open
    std::vector<ReplaceResult> m_replaceLog;
    bool m_replaceStopped = false;
    // The header's two counts, drawn in the program language by Render (per mode: files and
    // folders found, matches and the files that hold them, occurrences and files replaced).
    int m_headerFirst = 0;
    int m_headerSecond = 0;
    int m_listed = 0;        // matches in the lists (SearchResult::truncated: not all of them)

    void RenderHeader();
    void RenderFileResults();
    void RenderContentResults();
    void RenderReplaceLog();
};

} // namespace GGPKExp
