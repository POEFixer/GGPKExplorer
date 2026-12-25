#pragma once
#include <atomic>
#include <cstdint>
#include <functional>
#include <future>
#include <string>
#include <vector>

namespace GGPKExp {

class GGPKManager;

// The archive's files with one of a column's extensions, for the path completion and the file
// picker. The archive holds about five million files, so they are collected once, on a worker.
//
// The entries point into the archive's own path strings: Clear() (which stops the worker and waits
// for it) must run before the archive closes. CellEditorPanel::Close does it, and every viewer is
// cleared before GGPKManager::Close.
class ArchiveFileList {
public:
    // `extensions` in lower case. Nothing happens when they are collected already or being collected.
    void Collect(const GGPKManager* manager, const std::vector<std::string>& extensions);
    void Clear();
    // True once the files are there.
    bool Ready();
    const std::vector<const std::string*>& Files() const { return m_files; }

private:
    std::vector<std::string> m_extensions;
    std::vector<const std::string*> m_files;
    std::future<std::vector<const std::string*>> m_future;
    std::atomic<bool> m_cancel{false};
};

// The files of such a list whose path holds a text. A list can hold more than a million files and
// the search runs on the thread that draws the overlay, so each frame spends only a few
// milliseconds on it and shows what was found so far.
//
// It keeps entries of the list and its place in it: Clear() it whenever the list changes.
class ArchivePathSearch {
public:
    // Looks for `needle` (in lower case; empty: for nothing) from now on. A text that holds the
    // last one goes on with the files the last one left.
    void Search(const std::string& needle);
    void Clear() { Search({}); }
    // Goes on until every file was looked at, `limit` files were found (true) or the time is up
    // (false: call again in the next frame). `files` is the same list until the next Clear().
    bool Run(const std::vector<const std::string*>& files, size_t limit = SIZE_MAX, double milliseconds = kFrameMs);

    const std::string& Needle() const { return m_needle; }
    // In the order of the list.
    const std::vector<const std::string*>& Found() const { return m_found; }

    static constexpr double kFrameMs = 3.0;

private:
    std::string m_needle;
    std::vector<const std::string*> m_found;
    // Still to look at: m_left (what the last text had found) from m_nextLeft on, then the list from
    // m_nextFile on.
    std::vector<const std::string*> m_left;
    size_t m_nextLeft = 0;
    size_t m_nextFile = 0;
};

// The "Browse GGPK" window: the files of an ArchiveFileList with a search box. A click on a file
// calls onSelect with its full path. Render() runs every frame, outside any BeginChild.
class GgpkTreePicker {
public:
    // `files` must outlive the picker's open window (Close it before the list is cleared).
    void Open(ArchiveFileList* files, std::function<void(const std::string&)> onSelect);
    void Close();
    void Render();

private:
    ArchiveFileList* m_files = nullptr;
    std::function<void(const std::string&)> m_onSelect;
    bool m_open = false;

    std::string m_search;
    double m_lastTypeTime = 0.0;
    ArchivePathSearch m_filter;   // takes m_search shortly after the last key

    bool UpdateFilter();
};

} // namespace GGPKExp
