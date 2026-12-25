#pragma once
#include "../core/VirtualTree.h"
#include <atomic>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace GGPKExp {

/// Ctrl+P: type a few letters of a path and open it. Every file of the archive is searched,
/// whatever the tree shows, on a thread of its own (an archive holds millions of files).
class QuickJumpDialog {
public:
    using NavigateCallback = std::function<void(const std::string&)>;

    ~QuickJumpDialog() { Stop(); }

    void SetTree(VirtualTree* tree) { m_tree = tree; }
    void SetOnNavigate(NavigateCallback cb) { m_onNavigate = std::move(cb); }

    void Open();
    void Render();
    /// Closes it and asks its search to stop; it ends on its own thread (IsSearching).
    void Cancel() { Hide(); }
    bool IsSearching() const { return m_walking.load(); }
    /// Cancel and wait for the thread: before the tree is cleared.
    void Stop();

private:
    static constexpr size_t kResults = 20;
    static constexpr double kTypingPause = 0.12;   // seconds without a key before a search starts

    void Hide();
    void Search(const std::string& query);         // "" = none; the one before it is dropped
    void Worker();
    bool TakeResults();                            // true when new ones arrived

    VirtualTree* m_tree = nullptr;                 // non-owning, lifetime guaranteed by GGPKExplorer
    NavigateCallback m_onNavigate;

    // The drawing thread's
    bool m_openRequested = false;
    bool m_shown = false;
    bool m_needsFocus = false;
    char m_text[256] = {};
    double m_searchAt = 0.0;                       // when the text typed last is searched, 0 = done
    std::vector<std::string> m_results;            // paths, best first
    bool m_searching = false;
    bool m_openFirst = false;                      // Enter came before the results: open the best one
    int m_selected = 0;

    // Shared with the worker
    std::thread m_worker;
    std::mutex m_mutex;
    std::condition_variable m_wake;
    std::atomic<uint32_t> m_wanted{ 0 };           // the newest search; a scan for an older one stops
    std::string m_query;                           // of m_wanted, in small letters
    uint32_t m_answered = 0;
    std::vector<std::string> m_answer;
    bool m_answerReady = false;
    std::atomic<bool> m_walking{ false };          // the worker visits the tree's nodes
    bool m_quit = false;
};

} // namespace GGPKExp
