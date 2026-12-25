// Plugins/GGPKExplorer/ui/ShellRequests.h
// What the user asked the explorer to do next (open a file, close it for a folder, Load, Unload,
// F5) and whether it has to wait for an answer about unsaved work. Anything may post a request at
// any point of a frame; GGPKExplorer runs it before the content is drawn, so a viewer never drops
// a texture the frame already uses, and the selection, the status bar and the history change only
// when it really runs. STL only: tests/UiLogicTests.cpp checks it without ImGui.
#pragma once
#include "NavHistory.h"

#include <optional>
#include <string>
#include <utility>

namespace GGPKExp {

struct ShellRequest {
    enum class Kind { Open, Load, Unload, Reload };
    Kind kind = Kind::Open;
    // Open: the tree path of a file or a folder. A path and never a node: the answer may come
    // after the archive was opened again.
    std::string path;
    int line = -1;            // the text line to go to, ...
    int row = -1;             // ... or the table row
    bool reveal = true;       // open its folders and scroll the tree to it
    NavHistory::Step step = NavHistory::Step::Visit;

    static ShellRequest Archive(Kind kind) {
        ShellRequest request;
        request.kind = kind;
        return request;
    }
};

// What would be lost if the request ran now.
struct UnsavedWork {
    bool openFile = false;   // edits of the file that is shown
    bool archive = false;    // written files whose saving failed (Load, Unload and F5 close the archive)
};

class ShellRequestGate {
public:
    // The newest request counts: one still waiting for an answer is replaced.
    void Post(ShellRequest request) {
        m_pending = std::move(request);
        m_discard = false;
    }

    // The request to run now. Nothing while the user still has to answer (Asking).
    std::optional<ShellRequest> Next(const UnsavedWork& unsaved, const std::string& shownPath) {
        if (!m_pending || Asking(unsaved, shownPath)) return std::nullopt;
        m_discard = false;
        return std::exchange(m_pending, std::nullopt);
    }

    bool Asking(const UnsavedWork& unsaved, const std::string& shownPath) const {
        if (!m_pending || m_discard) return false;
        if (m_pending->kind != ShellRequest::Kind::Open) return unsaved.openFile || unsaved.archive;
        return m_pending->path != shownPath && unsaved.openFile;
    }

    const ShellRequest* Pending() const { return m_pending ? &*m_pending : nullptr; }

    // The answers. "Save" needs none: once the edits are saved, Next lets the request go.
    void Discard() { m_discard = m_pending.has_value(); }
    void Keep() { Clear(); }
    // Something else came up that the user has not decided about: "Discard" was not the answer to it.
    void AskAgain() { m_discard = false; }

    void Clear() {
        m_pending.reset();
        m_discard = false;
    }

private:
    std::optional<ShellRequest> m_pending;
    bool m_discard = false;
};

} // namespace GGPKExp
