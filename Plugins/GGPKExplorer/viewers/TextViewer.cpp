#include "TextViewer.h"
#include "LineEnds.h"
#pragma warning(push, 0)
#include <TextEditor.h>
#pragma warning(pop)
#include <imgui.h>
#include <algorithm>
#include <functional>
#include <stdexcept>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>

namespace GGPKExp {

TextViewer::TextViewer() = default;

void TextViewer::EnsureEditor() {
    if (!m_editor) {
        m_editor = std::make_unique<TextEditor>();
        m_editor->SetReadOnlyEnabled(false);
        m_editor->SetShowWhitespacesEnabled(false);
    }
}

TextViewer::~TextViewer() = default;

void TextViewer::LoadData(std::vector<uint8_t> data, const std::string& path) {
    m_filename = path;
    m_error.clear();
    m_saveError.clear();
    try {
        std::string text = DetectAndConvertEncoding(data);

        // Null bytes can crash TextEditor. A save writes the text without them.
        text.erase(std::remove(text.begin(), text.end(), '\0'), text.end());

        m_crlf = LineEnds::UsesCrLf(text);

        EnsureEditor();
        m_editor->SetText(text);
        m_editor->SetReadOnlyEnabled(false);
        MarkSaved({});
        m_loaded = true;
        SelectGrammar(path);
    } catch (const std::exception& e) {
        m_error = std::string("Failed to load: ") + e.what();
        m_loaded = false;
    } catch (...) {
        m_error = "Failed to load: unknown error";
        m_loaded = false;
    }
}

void TextViewer::Clear() {
    if (m_editor) m_editor->SetText("");
    m_loaded = false;
    m_filename.clear();
    m_error.clear();
    m_saveError.clear();
    MarkSaved({});
    pendingNavPath.clear();
    m_notFoundPath.clear();
    m_notFoundTimer = 0.0f;
}

void TextViewer::Render() {
    if (!m_loaded) {
        if (!m_error.empty()) {
            ImGui::TextColored(ImVec4(1.0f, 0.3f, 0.3f, 1.0f), "Error: %s", m_error.c_str());
        } else {
            ImGui::TextDisabled("No text loaded");
        }
        return;
    }

    {
        const bool unsaved = HasUnsavedChanges();
        if (!unsaved) m_saveError.clear();   // undone: there is nothing left to save
        if (unsaved && m_onSave) {
            if (ImGui::Button("Save")) SaveChanges();
            ImGui::SameLine();
        }
        ImGui::TextDisabled("%s", m_filename.c_str());
        if (!m_saveError.empty()) {
            ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.45f, 0.45f, 1.0f));
            ImGui::TextWrapped("Not saved: %s", m_saveError.c_str());
            ImGui::PopStyleColor();
            // An archive opened while the game ran stays read-only until the next Load, and Load
            // empties the editor.
            ImGui::TextWrapped("Your changes stay in the editor until the next Load. To keep them, copy the text "
                               "(Ctrl+A, Ctrl+C), close the game, press Load, open the file again, paste the text "
                               "over it (Ctrl+A, Ctrl+V) and save.");
        }
    }

    // The editor and the path links below count in columns: they need a monospace font.
    {
        ImGuiIO& io = ImGui::GetIO();
        const unsigned int atlasFontId = io.Fonts->Fonts.Size > 0 ? io.Fonts->Fonts[0]->FontId : 0u;
        if (!m_monoFontSearched || m_monoFontAtlas != io.Fonts || m_monoFontAtlasFontId != atlasFontId) {
            m_monoFont = FindMonoFont();
            m_monoFontSearched = true;
            m_monoFontAtlas = io.Fonts;
            m_monoFontAtlasFontId = atlasFontId;
        }
    }
    if (m_monoFont) ImGui::PushFont(m_monoFont, m_monoFont->LegacySize);
    m_editor->Render("##TextViewer");
    if (m_monoFont) ImGui::PopFont();

    // Quoted paths are links while Ctrl is held: underlined under the mouse, opened by a click.
    {
        ImVec2 editorMin = ImGui::GetItemRectMin();
        ImVec2 editorMax = ImGui::GetItemRectMax();
        ImVec2 mousePos = ImGui::GetMousePos();

        bool ctrlHeld = ImGui::GetIO().KeyCtrl;
        bool mouseInEditor = mousePos.x >= editorMin.x && mousePos.x <= editorMax.x &&
                             mousePos.y >= editorMin.y && mousePos.y <= editorMax.y;

        if (ctrlHeld && mouseInEditor && m_editor->GetLineCount() > 0) {
            ImVec2 contentOrigin = m_editor->GetContentScreenPos();
            float charW = m_editor->GetCharAdvanceX();
            float lineH = m_editor->GetLineHeight();
            float textStartX = m_editor->GetTextStartX();
            int tabSize = m_editor->GetTabSize();

            int hoveredLine = static_cast<int>(floorf((mousePos.y - contentOrigin.y) / lineH));
            int hoveredVisualCol = static_cast<int>(floorf((mousePos.x - contentOrigin.x - textStartX) / charW));

            int firstVisible = m_editor->GetFirstVisibleLine();
            int lastVisible = m_editor->GetLastVisibleLine();
            if (hoveredLine >= firstVisible && hoveredLine <= lastVisible &&
                hoveredLine >= 0 && hoveredLine < m_editor->GetLineCount() && hoveredVisualCol >= 0) {

                std::string lineText = m_editor->GetLineText(hoveredLine);

                // Visual column -> byte index in the line (a tab spans several columns).
                int hoveredRawCol = 0;
                {
                    int vc = 0;
                    for (int i = 0; i < static_cast<int>(lineText.size()); ++i) {
                        if (vc >= hoveredVisualCol) break;
                        if (lineText[i] == '\t')
                            vc += tabSize - (vc % tabSize);
                        else
                            vc++;
                        hoveredRawCol = i + 1;
                    }
                }

                auto link = FindPathAtColumn(lineText, hoveredRawCol);

                if (link) {
                    auto rawToVisual = [&](int rawCol) -> int {
                        int vc = 0;
                        for (int i = 0; i < rawCol && i < static_cast<int>(lineText.size()); ++i) {
                            if (lineText[i] == '\t')
                                vc += tabSize - (vc % tabSize);
                            else
                                vc++;
                        }
                        return vc;
                    };
                    int visualStart = rawToVisual(link->startCol);
                    int visualEnd = rawToVisual(link->endCol);

                    float startX = contentOrigin.x + textStartX + visualStart * charW;
                    float endX = contentOrigin.x + textStartX + visualEnd * charW;
                    float lineY = contentOrigin.y + hoveredLine * lineH + lineH - 1.0f;

                    startX = (startX < editorMin.x) ? editorMin.x : startX;
                    endX = (endX > editorMax.x) ? editorMax.x : endX;

                    if (startX < endX && lineY >= editorMin.y && lineY <= editorMax.y) {
                        auto* drawList = ImGui::GetForegroundDrawList();
                        drawList->AddLineH(startX, endX, lineY, IM_COL32(102, 204, 255, 230), 1.0f);
                    }

                    ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
                    ImGui::SetTooltip("Navigate to %s", link->path.c_str());

                    if (ImGui::IsMouseClicked(0)) {
                        pendingNavPath = link->path;
                    }
                }
            }
        }
    }

    // "File not found": shown for 2 seconds, fading in the last one.
    if (m_notFoundTimer > 0.0f) {
        float dt = ImGui::GetIO().DeltaTime;
        m_notFoundTimer -= dt;

        float alpha = (m_notFoundTimer > 1.0f) ? 1.0f : m_notFoundTimer;
        if (alpha > 0.0f) {
            char toastBuf[256];
            snprintf(toastBuf, sizeof(toastBuf), "File not found: %s", m_notFoundPath.c_str());
            ImVec2 textSize = ImGui::CalcTextSize(toastBuf);
            ImVec2 winPos = ImGui::GetWindowPos();
            ImVec2 winSize = ImGui::GetWindowSize();
            float px = winPos.x + winSize.x - textSize.x - 16.0f;
            float py = winPos.y + 8.0f;

            auto* drawList = ImGui::GetForegroundDrawList();
            ImU32 bgCol = IM_COL32(40, 0, 0, static_cast<int>(180 * alpha));
            ImU32 textCol = IM_COL32(255, 100, 100, static_cast<int>(255 * alpha));
            drawList->AddRectFilled(
                ImVec2(px - 6.0f, py - 2.0f),
                ImVec2(px + textSize.x + 6.0f, py + textSize.y + 2.0f),
                bgCol, 4.0f);
            drawList->AddText(ImVec2(px, py), textCol, toastBuf);
        }

        if (m_notFoundTimer <= 0.0f) {
            m_notFoundTimer = 0.0f;
            m_notFoundPath.clear();
        }
    }
}

void TextViewer::MarkSaved(std::string_view text) {
    m_savedUndoIndex = m_editor ? m_editor->GetUndoIndex() : 0;
    m_leftSavedIndex = false;
    m_savedTextHash = m_savedUndoIndex > 0 ? std::hash<std::string_view>{}(text) : 0;
}

bool TextViewer::HasUnsavedChanges() const {
    if (!m_editor) return false;
    if (m_editor->GetUndoIndex() != m_savedUndoIndex) {
        m_leftSavedIndex = true;
        return true;
    }
    if (m_leftSavedIndex && m_savedUndoIndex > 0) {
        if (std::hash<std::string>{}(m_editor->GetText()) != m_savedTextHash) {
            m_savedUndoIndex = -1;
            return true;
        }
        m_leftSavedIndex = false;
    }
    return false;
}

bool TextViewer::SaveChanges() {
    if (!m_editor || !m_onSave) return false;
    m_saveError.clear();
    const std::string text = m_editor->GetText();
    if (!m_onSave(m_crlf ? LineEnds::ToCrLf(text) : text, &m_saveError)) {
        if (m_saveError.empty()) m_saveError = "the archive refused the write.";
        return false;
    }
    MarkSaved(text);
    return true;
}

void TextViewer::ScrollToLine(int line) {
    if (!m_loaded || line < 1) return;
    m_editor->SetViewAtLine(line - 1, TextEditor::SetViewAtLineMode::Centered);
    m_editor->SetCursorPosition(line - 1, 0);
}

int TextViewer::FirstVisibleLine() const {
    return m_loaded ? m_editor->GetFirstVisibleLine() + 1 : 1;
}

void TextViewer::ShowFromLine(int line) {
    if (m_loaded && line > 1) m_editor->SetViewAtLine(line - 1, TextEditor::SetViewAtLineMode::FirstVisibleLine);
}

void TextViewer::ShowNotFound(const std::string& path) {
    m_notFoundPath = path;
    m_notFoundTimer = 2.0f;
}

std::optional<PathLink> TextViewer::FindPathAtColumn(const std::string& lineText, int column) {
    size_t pos = 0;
    while (pos < lineText.size()) {
        size_t openQuote = lineText.find('"', pos);
        if (openQuote == std::string::npos)
            break;

        size_t closeQuote = lineText.find('"', openQuote + 1);
        if (closeQuote == std::string::npos)
            break;

        int startCol = static_cast<int>(openQuote);
        int endCol = static_cast<int>(closeQuote + 1);

        if (column >= startCol && column < endCol) {
            std::string content = lineText.substr(openQuote + 1, closeQuote - openQuote - 1);

            // A path holds a '/' and ends in an extension of 1 to 10 letters or digits.
            if (content.find('/') == std::string::npos) {
                pos = closeQuote + 1;
                continue;
            }

            auto dotPos = content.rfind('.');
            if (dotPos == std::string::npos || dotPos == content.size() - 1) {
                pos = closeQuote + 1;
                continue;
            }
            std::string ext = content.substr(dotPos + 1);
            if (ext.empty() || ext.size() > 10) {
                pos = closeQuote + 1;
                continue;
            }
            bool validExt = true;
            for (char c : ext) {
                if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'))) {
                    validExt = false;
                    break;
                }
            }
            if (!validExt) {
                pos = closeQuote + 1;
                continue;
            }

            return PathLink{ content, startCol, endCol };
        }

        pos = closeQuote + 1;
    }
    return std::nullopt;
}

void TextViewer::SelectGrammar(const std::string& filename) {
    auto dot = filename.rfind('.');
    if (dot == std::string::npos) return;
    std::string ext = filename.substr(dot);
    std::transform(ext.begin(), ext.end(), ext.begin(), ::tolower);

    if (ext == ".lua") {
        m_editor->SetLanguageDefinition(TextEditor::LanguageDefinitionId::Lua);
    } else if (ext == ".hlsl" || ext == ".fx" || ext == ".ffx") {
        m_editor->SetLanguageDefinition(TextEditor::LanguageDefinitionId::Hlsl);
    } else if (ext == ".glsl") {
        m_editor->SetLanguageDefinition(TextEditor::LanguageDefinitionId::Glsl);
    } else if (ext == ".json" || ext == ".hideout" || ext == ".atl") {
        m_editor->SetLanguageDefinition(TextEditor::LanguageDefinitionId::Json);
    } else if (ext == ".py") {
        m_editor->SetLanguageDefinition(TextEditor::LanguageDefinitionId::Python);
    } else if (ext == ".sql") {
        m_editor->SetLanguageDefinition(TextEditor::LanguageDefinitionId::Sql);
    } else if (ext == ".cpp" || ext == ".h" || ext == ".hpp" || ext == ".c" || ext == ".cc") {
        m_editor->SetLanguageDefinition(TextEditor::LanguageDefinitionId::Cpp);
    } else if (ext == ".cs") {
        m_editor->SetLanguageDefinition(TextEditor::LanguageDefinitionId::Cs);
    } else if (ext == ".csd") {
        m_editor->SetLanguageDefinition(TextEditor::LanguageDefinitionId::Csd);
    } else if (ext == ".ot" || ext == ".otc" || ext == ".it" || ext == ".itc" ||
               ext == ".pet" || ext == ".sm" || ext == ".trl" ||
               ext == ".act" || ext == ".ao" || ext == ".amd" || ext == ".arm" ||
               ext == ".env" || ext == ".epk" || ext == ".mat" || ext == ".mtd" ||
               ext == ".tgr" || ext == ".tgt" || ext == ".tsi" || ext == ".rs" ||
               ext == ".dgr" || ext == ".tmd" || ext == ".cht" || ext == ".ecf" ||
               ext == ".dct" || ext == ".dlp" || ext == ".ddt" || ext == ".fgp" ||
               ext == ".gft" || ext == ".toy" || ext == ".tst" || ext == ".gt" ||
               ext == ".tmo" || ext == ".et" || ext == ".clt" || ext == ".fxgraph" ||
               ext == ".atlas" || ext == ".ai" || ext == ".cfg" || ext == ".red" ||
               ext == ".ui") {
        m_editor->SetLanguageDefinition(TextEditor::LanguageDefinitionId::Poe);
    } else {
        m_editor->SetLanguageDefinition(TextEditor::LanguageDefinitionId::None);
    }
}

::ImFont* TextViewer::FindMonoFont() {
    auto& io = ImGui::GetIO();
    float fontSize = ImGui::GetFontSize();
    for (int i = 0; i < io.Fonts->Fonts.Size; ++i) {
        ImFont* f = io.Fonts->Fonts[i];
        if (!f->IsLoaded()) continue;
        float wW = f->CalcTextSizeA(fontSize, FLT_MAX, -1.0f, "W").x;
        float wi = f->CalcTextSizeA(fontSize, FLT_MAX, -1.0f, "i").x;
        if (std::abs(wW - wi) < 0.5f) return f;
    }
    return nullptr;
}

std::string TextViewer::DetectAndConvertEncoding(const std::vector<uint8_t>& data) {
    if (data.empty()) return {};

    m_originalEncoding = GGPKExp::DetectEncoding(data.data(), data.size());

    m_originalHadBom = false;
    if (data.size() >= 3 && data[0] == 0xEF && data[1] == 0xBB && data[2] == 0xBF)
        m_originalHadBom = true;
    else if (data.size() >= 2 && ((data[0] == 0xFF && data[1] == 0xFE) || (data[0] == 0xFE && data[1] == 0xFF)))
        m_originalHadBom = true;

    return GGPKExp::DecodeToUtf8(data.data(), data.size(), m_originalEncoding);
}

} // namespace GGPKExp
