#include "FileDialogs.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>
#include <shobjidl.h>
#include <wrl/client.h>

#pragma comment(lib, "ole32.lib")

namespace GGPKExp {

namespace {

using Microsoft::WRL::ComPtr;

// Visible windows only: the thread also owns hidden helper windows (input method, COM). A nested
// prompt of the dialog ("overwrite?") is one of its windows, so it closes too.
BOOL CALLBACK PostCloseTo(HWND hwnd, LPARAM) {
    if (IsWindowVisible(hwnd)) PostMessageW(hwnd, WM_CLOSE, 0, 0);
    return TRUE;
}

// Lives on the thread's stack, longer than the dialog that holds it.
class Events final : public IFileDialogEvents {
public:
    explicit Events(const std::atomic<bool>& closing) : m_closing(closing) {}

    IFACEMETHODIMP QueryInterface(REFIID riid, void** out) override {
        if (!out) return E_POINTER;
        *out = riid == __uuidof(IUnknown) || riid == __uuidof(IFileDialogEvents) ? this : nullptr;
        return *out ? S_OK : E_NOINTERFACE;
    }
    IFACEMETHODIMP_(ULONG) AddRef() override { return 2; }
    IFACEMETHODIMP_(ULONG) Release() override { return 1; }

    // Comes as the dialog opens: the first moment its window is known.
    IFACEMETHODIMP OnFolderChange(IFileDialog* dialog) override {
        if (m_seen) return S_OK;
        ComPtr<IOleWindow> window;
        HWND hwnd = nullptr;
        if (FAILED(dialog->QueryInterface(IID_PPV_ARGS(&window))) || FAILED(window->GetWindow(&hwnd)) || !hwnd)
            return S_OK;
        m_seen = true;
        SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        SetForegroundWindow(hwnd);
        if (m_closing.load()) PostMessageW(hwnd, WM_CLOSE, 0, 0);   // PostClose found no window yet
        return S_OK;
    }

    IFACEMETHODIMP OnFileOk(IFileDialog*) override { return S_OK; }
    IFACEMETHODIMP OnFolderChanging(IFileDialog*, IShellItem*) override { return S_OK; }
    IFACEMETHODIMP OnSelectionChange(IFileDialog*) override { return S_OK; }
    IFACEMETHODIMP OnShareViolation(IFileDialog*, IShellItem*, FDE_SHAREVIOLATION_RESPONSE*) override { return S_OK; }
    IFACEMETHODIMP OnTypeChange(IFileDialog*) override { return S_OK; }
    IFACEMETHODIMP OnOverwrite(IFileDialog*, IShellItem*, FDE_OVERWRITE_RESPONSE*) override { return S_OK; }

private:
    const std::atomic<bool>& m_closing;
    bool m_seen = false;
};

std::optional<std::wstring> Ask(const FileDialogRequest& request, HWND owner, const std::atomic<bool>& closing) {
    Events events(closing);
    ComPtr<IFileDialog> dialog;
    const bool save = request.mode == FileDialogRequest::Mode::Save;
    if (FAILED(CoCreateInstance(save ? CLSID_FileSaveDialog : CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(&dialog))))
        return std::nullopt;

    // No change of the working directory: the program's own relative paths start from it.
    FILEOPENDIALOGOPTIONS options = 0;
    dialog->GetOptions(&options);
    options |= FOS_FORCEFILESYSTEM | FOS_NOCHANGEDIR | FOS_PATHMUSTEXIST;
    switch (request.mode) {
    case FileDialogRequest::Mode::Open:   options |= FOS_FILEMUSTEXIST; break;
    case FileDialogRequest::Mode::Save:   options |= FOS_OVERWRITEPROMPT; break;
    case FileDialogRequest::Mode::Folder: options |= FOS_PICKFOLDERS; break;
    }
    if (FAILED(dialog->SetOptions(options))) return std::nullopt;

    if (!request.title.empty()) dialog->SetTitle(request.title.c_str());
    if (!request.filters.empty()) {
        std::vector<COMDLG_FILTERSPEC> filters;
        for (const auto& [label, masks] : request.filters) filters.push_back({ label.c_str(), masks.c_str() });
        dialog->SetFileTypes(static_cast<UINT>(filters.size()), filters.data());
    }
    if (!request.fileName.empty()) dialog->SetFileName(request.fileName.c_str());
    if (!request.defaultExtension.empty()) dialog->SetDefaultExtension(request.defaultExtension.c_str());

    DWORD cookie = 0;
    if (FAILED(dialog->Advise(&events, &cookie))) return std::nullopt;
    const HRESULT shown = dialog->Show(owner);
    dialog->Unadvise(cookie);
    if (FAILED(shown)) return std::nullopt;   // Cancel, or closed by PostClose

    ComPtr<IShellItem> item;
    PWSTR path = nullptr;
    if (FAILED(dialog->GetResult(&item)) || FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &path)))
        return std::nullopt;
    std::wstring chosen(path);
    CoTaskMemFree(path);
    return chosen;
}

} // namespace

FileDialogs& FileDialogs::Shared() {
    // Never destroyed: at the program's end its thread is gone before a destructor could wait for
    // it. OnDisable closes it.
    static FileDialogs* const dialogs = new FileDialogs;
    return *dialogs;
}

bool FileDialogs::Refuse(Refusal why) const {
    if (m_onRefused) m_onRefused(why);
    return false;
}

bool FileDialogs::Show(FileDialogRequest request, Chosen onChosen) {
    if (!onChosen) return false;
    if (IsOpen()) return Refuse(Refusal::AlreadyOpen);
    if (m_thread.joinable()) m_thread.join();
    m_closing.store(false);
    m_done.store(false);
    m_answer.reset();
    const void* owner = request.owner;
    try {
        m_thread = std::thread(&FileDialogs::Run, this, std::move(request), static_cast<void*>(GetForegroundWindow()));
    } catch (...) {
        return Refuse(Refusal::NoThread);
    }
    m_onChosen = std::move(onChosen);
    m_owner = owner;
    return true;
}

void FileDialogs::Run(FileDialogRequest request, void* foreground) {
    m_threadId.store(GetCurrentThreadId());
    std::optional<std::wstring> answer;
    // Nothing may leave this thread: an exception here would end the program over a file dialog.
    try {
        if (SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE))) {
            // A hidden topmost owner of this thread puts the dialog above the topmost overlay.
            // Never the program's window: its thread must not wait for anything here.
            HWND owner = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW, L"STATIC", L"", WS_POPUP, 0, 0, 0, 0,
                                         nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
            if (owner) {
                if (!m_closing.load()) answer = Ask(request, owner, m_closing);
                DestroyWindow(owner);
            }
            CoUninitialize();
        }
        if (!m_closing.load() && foreground && IsWindow(static_cast<HWND>(foreground)))
            SetForegroundWindow(static_cast<HWND>(foreground));
    } catch (...) {
        answer.reset();
    }
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_answer = std::move(answer);
    }
    m_threadId.store(0);
    m_done.store(true);
}

void FileDialogs::PostClose() {
    m_closing.store(true);
    if (const DWORD thread = m_threadId.load()) EnumThreadWindows(thread, PostCloseTo, 0);
}

void FileDialogs::Poll(bool closeNow, bool takeAnswer) {
    if (!IsOpen()) return;
    if (!m_done.load()) {
        if (closeNow) PostClose();   // on every frame: a nested prompt takes the first one
        return;
    }
    if (!takeAnswer) return;
    // Its last steps (the shell's DLLs unload) can take many frames: no wait for them here.
    if (WaitForSingleObject(m_thread.native_handle(), 0) != WAIT_OBJECT_0) return;
    m_thread.join();
    const Chosen onChosen = std::exchange(m_onChosen, nullptr);
    std::optional<std::wstring> answer;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        answer = std::exchange(m_answer, std::nullopt);
    }
    if (answer) onChosen(*answer);
}

void FileDialogs::Close() {
    m_onChosen = nullptr;
    if (!m_thread.joinable()) return;
    while (!m_done.load()) {
        PostClose();
        // A message the closing dialog sends to a window of this thread must not wait for us.
        MSG msg;
        PeekMessageW(&msg, nullptr, 0, 0, PM_NOREMOVE | PM_QS_SENDMESSAGE);
        Sleep(10);
    }
    m_thread.join();
}

} // namespace GGPKExp
