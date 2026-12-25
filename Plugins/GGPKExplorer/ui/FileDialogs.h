// Plugins/GGPKExplorer/ui/FileDialogs.h
// The explorer's Windows file dialogs (open, save, choose a folder). The plugin draws on the
// program's one loop thread: a dialog shown there stops the radar, every overlay and the trade
// upkeep until it is closed. So a dialog runs on a thread of its own, above every window, and its
// answer is taken by Poll on a later frame. One dialog at a time.
//
// `Chosen` runs on the drawing thread, frames later: it holds copies (a path, a format), never a
// tree row or a record, and looks its file up again. It may read or write the archive.
#pragma once
#include <atomic>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace GGPKExp {

struct FileDialogRequest {
    enum class Mode { Open, Save, Folder };
    Mode mode = Mode::Open;
    std::wstring title;
    std::wstring fileName;           // Save: the name offered
    std::wstring defaultExtension;   // without the dot; added when the user types none
    std::vector<std::pair<std::wstring, std::wstring>> filters;   // label, masks ("*.a;*.b")
    const void* owner = nullptr;     // whose answer it is (CloseFor)

    // One file type and "All files", as the viewers ask (English, like the viewers).
    static FileDialogRequest ForType(Mode mode, const wchar_t* extension, const wchar_t* label, const void* owner,
                                     std::wstring fileName = {}) {
        FileDialogRequest request;
        request.mode = mode;
        request.fileName = std::move(fileName);
        request.defaultExtension = extension;
        const std::wstring masks = std::wstring(L"*.") + extension;
        request.filters = { { std::wstring(label) + L" (" + masks + L")", masks }, { L"All Files (*.*)", L"*.*" } };
        request.owner = owner;
        return request;
    }
};

class FileDialogs {
public:
    using Chosen = std::function<void(const std::wstring& path)>;
    enum class Refusal { AlreadyOpen, NoThread };
    using Refused = std::function<void(Refusal why)>;

    FileDialogs() = default;
    ~FileDialogs() { Close(); }
    FileDialogs(const FileDialogs&) = delete;
    FileDialogs& operator=(const FileDialogs&) = delete;

    /// The explorer's one instance: the panels and the viewers share it.
    static FileDialogs& Shared();

    /// Tells the user why a button opened no dialog, whichever button it was.
    void SetOnRefused(Refused onRefused) { m_onRefused = std::move(onRefused); }

    /// False when one is open already, or no thread could be started (SetOnRefused says it).
    bool Show(FileDialogRequest request, Chosen onChosen);
    bool IsOpen() const { return m_onChosen != nullptr; }

    /// Drawing thread, every frame: takes the answer (nothing for Cancel). `closeNow` closes the
    /// dialog: the program sends clicks of its own, and one could land in it. Without `takeAnswer`
    /// an answer that is there waits: `Chosen` would stand still while the archive is being saved.
    void Poll(bool closeNow, bool takeAnswer);

    /// Closes the dialog unanswered and waits for its thread: before the archive its answer is
    /// about closes, and before the DLL can be unloaded.
    void Close();
    /// The same when it is this owner's: the table or picture it was opened for is gone.
    void CloseFor(const void* owner) { if (IsOpen() && m_owner == owner) Close(); }

private:
    void Run(FileDialogRequest request, void* foreground);
    void PostClose();
    bool Refuse(Refusal why) const;

    // The drawing thread's
    Refused m_onRefused;
    Chosen m_onChosen;
    const void* m_owner = nullptr;
    std::thread m_thread;

    // Shared with the dialog's thread
    std::atomic<bool> m_closing{ false };
    std::atomic<bool> m_done{ false };
    std::atomic<unsigned long> m_threadId{ 0 };
    std::mutex m_mutex;
    std::optional<std::wstring> m_answer;
};

} // namespace GGPKExp
