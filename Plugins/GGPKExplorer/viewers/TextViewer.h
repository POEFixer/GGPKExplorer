#pragma once
#include "IViewer.h"
#include "../core/TextEncoding.h"
#include <string>
#include <string_view>
#include <vector>
#include <cstdint>
#include <memory>
#include <functional>
#include <utility>
#include <optional>

class TextEditor;
struct ImFont;

namespace GGPKExp {

struct PathLink {
    std::string path;   // without the quotes
    int startCol;       // byte index of the opening quote in the line
    int endCol;         // one past the closing quote
};

class TextViewer : public IViewer {
public:
    TextViewer();
    ~TextViewer();

    void LoadData(std::vector<uint8_t> data, const std::string& path) override;
    void Clear() override;
    void Render() override;

    bool HasPendingNavigation() const override { return !pendingNavPath.empty(); }
    std::string TakePendingNavigation() override {
        std::string path = std::move(pendingNavPath);
        pendingNavPath.clear();
        return path;
    }

    bool HasUnsavedChanges() const;
    TextEncoding GetOriginalEncoding() const { return m_originalEncoding; }
    bool OriginalHadBom() const { return m_originalHadBom; }
    // Writes the text (UTF-8, with the line endings the file had) into the archive; false with the
    // reason in *error.
    using SaveCallback = std::function<bool(const std::string& text, std::string* error)>;
    void SetOnSave(SaveCallback cb) { m_onSave = std::move(cb); }
    // False when nothing was written: the text stays unsaved and GetSaveError() says why.
    bool SaveChanges();
    const std::string& GetSaveError() const { return m_saveError; }
    void ScrollToLine(int line);
    // The first line on screen (1-based), and back to it after a reload.
    int FirstVisibleLine() const;
    void ShowFromLine(int line);

    std::string pendingNavPath;     // set by Ctrl+Click on a path, taken by ContentPanel
    void ShowNotFound(const std::string& path);

private:
    std::unique_ptr<TextEditor> m_editor;
    std::string m_filename;
    // The saved text: the editor's undo position when it was loaded or saved, and the text's hash.
    // The position alone does not identify it: after a save, an undo and a new edit reach the same
    // position with another text. So once the position was left, coming back to it compares the
    // hash once; -1 is a saved text no undo can reach any more. Position 0 is always the loaded
    // text and has no hash: loading a file does not read the whole text back.
    mutable int m_savedUndoIndex = 0;
    mutable bool m_leftSavedIndex = false;
    size_t m_savedTextHash = 0;
    void MarkSaved(std::string_view text);   // `text`: the editor's, not used at position 0
    bool m_crlf = false;   // the file's lines end in "\r\n"
    TextEncoding m_originalEncoding = TextEncoding::UTF8;
    bool m_originalHadBom = false;

    SaveCallback m_onSave;
    std::string m_saveError;

    // Valid only for the atlas it was found in, identified by the atlas and its first font's FontId:
    // the host rebuilds its atlas when the language changes, which frees every ImFont, and the new
    // ones get new FontIds. Never keep a freed pointer.
    ::ImFont* m_monoFont = nullptr;
    bool m_monoFontSearched = false;
    const void* m_monoFontAtlas = nullptr;
    unsigned int m_monoFontAtlasFontId = 0;

    std::string m_notFoundPath;
    float m_notFoundTimer = 0.0f;

    static std::optional<PathLink> FindPathAtColumn(const std::string& lineText, int column);

    void EnsureEditor();
    static ::ImFont* FindMonoFont();
    void SelectGrammar(const std::string& filename);
    std::string DetectAndConvertEncoding(const std::vector<uint8_t>& data);
};

} // namespace GGPKExp
