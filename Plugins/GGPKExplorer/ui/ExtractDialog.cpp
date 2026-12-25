#include "ExtractDialog.h"
#include "JobMessages.h"
#include "QuickMatch.h"   // AsciiLowered
#include "UiText.h"
#include "../core/PathUtils.h"
#include <algorithm>
#include <cctype>
#include <cstdarg>
#include <filesystem>
#include <fstream>
#include <unordered_map>
#include <unordered_set>
#include <set>

namespace fs = std::filesystem;

namespace GGPKExp {

// The length of `path` up to and including its last '/'. An extraction strips it, so that the
// selected entry's own name stays in the output.
static size_t ParentPrefixLen(const std::string& path) {
    auto slash = path.rfind('/');
    return (slash != std::string::npos) ? slash + 1 : 0;
}

static std::string NameOf(const std::string& path) { return path.substr(ParentPrefixLen(path)); }

// A file's row in the Extract Options list: its extension in small letters.
static std::string FilterExtension(const std::string& name) {
    const auto dot = name.rfind('.');
    return dot != std::string::npos ? AsciiLowered(std::string_view(name).substr(dot)) : std::string("no_extension");
}

static void LogFmt(const ExtractDialog::LogCallback& log, const char* category, const char* fmt, ...) {
    if (!log) return;
    char buf[512];
    va_list args;
    va_start(args, fmt);
    vsnprintf(buf, sizeof(buf), fmt, args);
    va_end(args);
    log(category, buf);
}

ExtractDialog::~ExtractDialog() {
    JoinExtractThread();
}

void ExtractDialog::JoinExtractThread() {
    if (m_job) m_job->CancelAndJoin();
}

std::optional<JobProgress> ExtractDialog::Progress() const {
    if (!IsExtractRunning()) return std::nullopt;
    return JobProgress{ m_progressLabel, m_job->Done(), m_job->Total() };
}

void ExtractDialog::PollJob() {
    std::optional<ExtractJob::Summary> ended;
    {
        std::lock_guard<std::mutex> lock(m_endedMutex);
        ended.swap(m_ended);
    }
    if (!ended) return;
    const ExtractJob::Summary& s = *ended;

    const JobMessages::Outcome outcome = JobMessages::Extraction(s);
    if (m_statusBar) {
        if (outcome.failed) m_statusBar->Fail(outcome.text);
        else m_statusBar->Say(outcome.text);
    }

    if (!s.fatalError.empty())
        LogFmt(m_log, "Error", "GGPKExplorer: extraction stopped: %s", s.fatalError.c_str());
    LogFmt(m_log, "Info", "GGPKExplorer: extracted %zu/%zu files (%zu failed, %zu skipped) in %.1f s%s",
           s.written, s.total, s.failed, s.skipped, s.seconds, s.cancelled ? ", cancelled" : "");
    for (const auto& error : s.sampleErrors)
        LogFmt(m_log, "Error", "GGPKExplorer: not extracted: %s", error.c_str());
    if (s.failed > s.sampleErrors.size())
        LogFmt(m_log, "Error", "GGPKExplorer: ... and %zu more files not extracted",
               s.failed - s.sampleErrors.size());
}

// Shown in the status bar and written to the log: what was not done, and why.
void ExtractDialog::Fail(const char* key, const std::string& name, const std::string& reason) {
    if (m_statusBar) m_statusBar->Fail({ key, { { "name", name }, { "reason", reason } } });
    LogFmt(m_log, "Error", "GGPKExplorer: %s: %s", name.c_str(), reason.c_str());
}

void ExtractDialog::OpenExtractOptions(const std::string& dirPath) {
    m_extractOptions.targetDirPath = dirPath;
    CollectExtensionStats(dirPath);
    m_showExtractOptions = true;
}

void ExtractDialog::CollectExtensionStats(const std::string& dirPath) {
    m_extractOptions.filters.clear();

    if (!m_tree) return;

    std::unordered_map<std::string, int> extCounts;

    m_tree->ForEachFileUnder(dirPath, [&](const std::string& /*fullPath*/, const std::string& name, int64_t /*fileSize*/, void* /*nodePtr*/) {
        extCounts[FilterExtension(name)]++;
    });

    m_extractOptions.filters.reserve(extCounts.size());
    for (auto& [ext, count] : extCounts) {
        m_extractOptions.filters.push_back({ext, count, true});
    }
    std::sort(m_extractOptions.filters.begin(), m_extractOptions.filters.end(),
        [](const ExtractFilter& a, const ExtractFilter& b) { return a.count > b.count; });
}

void ExtractDialog::RenderExtractOptions() {
    if (!m_showExtractOptions) return;

    // The button row decides the width: it is the widest line in every language.
    const char* selectAllLabel = I18n::TrId("extract_select_all");
    const char* selectNoneLabel = I18n::TrId("extract_select_none");
    const char* extractLabel = I18n::TrId("extract_extract");
    const char* cancelLabel = I18n::TrId("common_cancel");
    const ImGuiStyle& style = ImGui::GetStyle();
    const float em = ImGui::GetFontSize();
    const float selectAllW = ButtonWidth(selectAllLabel, 7.5f);
    const float selectNoneW = ButtonWidth(selectNoneLabel, 7.5f);
    const float extractW = ButtonWidth(extractLabel, 7.0f);
    const float cancelW = ButtonWidth(cancelLabel, 7.0f);
    const float buttonsGap = em * 1.25f;
    const float buttonsW = selectAllW + selectNoneW + extractW + cancelW + style.ItemSpacing.x * 2.0f + buttonsGap;

    const ImVec2 screen = ImGui::GetMainViewport()->WorkSize;
    const float minW = (std::min)((std::max)(buttonsW, em * 28.0f) + style.WindowPadding.x * 2.0f, screen.x);
    const float minH = (std::min)(em * 22.0f, screen.y);
    ImGui::SetNextWindowSizeConstraints(ImVec2(minW, minH), ImVec2(FLT_MAX, FLT_MAX));
    ImGui::SetNextWindowSize(ImVec2(minW, (std::min)(em * 37.0f, screen.y)), ImGuiCond_Appearing);

    if (ImGui::Begin(I18n::TrId("extract_title"), &m_showExtractOptions,
            ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoCollapse)) {
        if (EscapeClosesWindow()) m_showExtractOptions = false;

        int totalIncluded = 0;
        for (const auto& f : m_extractOptions.filters)
            if (f.included) totalIncluded += f.count;
        ImGui::TextUnformatted(I18n::Tr("extract_step_types"));
        ImGui::SameLine(0.0f, ImGui::GetFontSize());
        ImGui::TextDisabled("%s", I18n::TrF("extract_selected_count", { { "count", Num("%d", totalIncluded) } }).c_str());

        ImGui::Spacing();

        // Below the table: a separator, the size line and its checkbox, a separator, the buttons.
        const bool buttonsFit = ImGui::GetContentRegionAvail().x + 0.5f >= buttonsW;
        const float bottomH = ImGui::GetFrameHeightWithSpacing() * (buttonsFit ? 2.0f : 3.0f)
                            + ImGui::GetTextLineHeightWithSpacing()
                            + (style.ItemSpacing.y + style.SeparatorSize) * 2.0f + style.ItemSpacing.y;

        float tableH = ImGui::GetContentRegionAvail().y - bottomH;
        if (tableH < 80.0f) tableH = 80.0f;

        ImGuiTableFlags tableFlags = ImGuiTableFlags_ScrollY | ImGuiTableFlags_RowBg
            | ImGuiTableFlags_Borders | ImGuiTableFlags_SizingFixedFit;

        if (ImGui::BeginTable("##ExtFilters", 3, tableFlags, ImVec2(-1, tableH))) {
            // Fixed columns fit their translated header and cells (width 0: not resizable).
            ImGui::TableSetupColumn(I18n::TrId("extract_col_include"),   ImGuiTableColumnFlags_WidthFixed, 0.0f);
            ImGui::TableSetupColumn(I18n::TrId("extract_col_extension"), ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableSetupColumn(I18n::TrId("extract_col_count"),     ImGuiTableColumnFlags_WidthFixed, 0.0f);
            ImGui::TableHeadersRow();

            ImGuiListClipper clipper;
            clipper.Begin(static_cast<int>(m_extractOptions.filters.size()));
            while (clipper.Step()) {
                for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
                    auto& f = m_extractOptions.filters[static_cast<size_t>(i)];
                    ImGui::TableNextRow();
                    ImGui::TableSetColumnIndex(0);
                    ImGui::PushID(i);
                    ImGui::Checkbox("##inc", &f.included);
                    ImGui::PopID();
                    ImGui::TableSetColumnIndex(1);
                    ImGui::TextUnformatted(f.extension == "no_extension" ? I18n::Tr("extract_no_extension")
                                                                         : f.extension.c_str());
                    ImGui::TableSetColumnIndex(2);
                    ImGui::Text("%d", f.count);
                }
            }
            clipper.End();
            ImGui::EndTable();
        }

        ImGui::Separator();
        ImGui::TextUnformatted(I18n::Tr("extract_step_size"));
        ImGui::Checkbox(I18n::TrId("extract_skip_larger"), &m_extractOptions.skipLargeFiles);
        if (m_extractOptions.skipLargeFiles) {
            ImGui::SameLine();
            ImGui::SetNextItemWidth(ImGui::GetFontSize() * 6.0f);
            int maxSize = static_cast<int>(m_extractOptions.maxFileSize);
            if (ImGui::InputInt("##maxSize", &maxSize, 0, 0)) {
                if (maxSize < 1) maxSize = 1;
                m_extractOptions.maxFileSize = maxSize;
            }
            ImGui::SameLine();
            const char* units[] = { I18n::Tr("unit_kb"), I18n::Tr("unit_mb"), I18n::Tr("unit_gb") };
            ImGui::SetNextItemWidth(ImGui::GetFontSize() * 4.5f);
            ImGui::Combo("##sizeUnit", &m_extractOptions.sizeUnit, units, 3);
        }

        ImGui::Separator();

        if (ImGui::Button(selectAllLabel, ImVec2(selectAllW, 0))) {
            for (auto& f : m_extractOptions.filters) f.included = true;
        }
        ImGui::SameLine();
        if (ImGui::Button(selectNoneLabel, ImVec2(selectNoneW, 0))) {
            for (auto& f : m_extractOptions.filters) f.included = false;
        }
        if (buttonsFit) ImGui::SameLine(0, buttonsGap);
        if (ImGui::Button(extractLabel, ImVec2(extractW, 0))) {
            m_showExtractOptions = false;
            ExtractDirectoryFiltered();
        }
        ImGui::SameLine();
        if (ImGui::Button(cancelLabel, ImVec2(cancelW, 0))) m_showExtractOptions = false;
    }
    ImGui::End();
}

void ExtractDialog::DoExtractFile(const SelectedEntry& file) {
    if (file.isDirectory || file.path.empty()) return;

    FileDialogRequest request;
    request.mode = FileDialogRequest::Mode::Save;
    request.title = Wide(I18n::Tr("dialog_extract_file_as"));
    request.fileName = PathUtils::Utf8ToWide(NameOf(file.path));
    if (const std::string ext = FilterExtension(NameOf(file.path)); ext.starts_with('.')) {
        std::string label = ext.substr(1);
        for (auto& c : label) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
        request.filters.push_back(DialogFilter(I18n::TrF("dialog_filter_ext_files", { { "ext", label } }),
                                               L"*" + PathUtils::Utf8ToWide(ext)));
    }
    request.filters.push_back(DialogFilter(I18n::Tr("dialog_filter_all_files"), L"*.*"));
    FileDialogs::Shared().Show(std::move(request),
                               [this, path = file.path](const std::wstring& target) { WriteFileTo(path, target); });
}

void ExtractDialog::WriteFileTo(const std::string& path, const std::wstring& target) {
    if (!m_manager) return;
    const std::string name = NameOf(path);
    // By its path again: the archive may have been opened anew while the dialog was open.
    const auto readResult = m_manager->ReadFile(m_manager->FindNodeByPath(path));
    if (!readResult) {
        Fail(I18n::Key("extract_file_failed"), name, readResult.error);
        return;
    }
    // An empty file is a file too: it is written empty. A short write is a failure, never half a file.
    const auto& data = readResult.value;
    std::string writeError;
    if (!WriteWholeFile(target, data.data(), data.size(), writeError)) {
        Fail(I18n::Key("extract_file_failed"), name, writeError);
        return;
    }
    if (m_statusBar)
        m_statusBar->Say({ I18n::Key("extract_file_done"), { { "name", name }, { "path", PathUtils::WideToUtf8(target) } } });
    LogFmt(m_log, "Info", "GGPKExplorer: extracted %s (%lld bytes)", name.c_str(), static_cast<long long>(data.size()));
}

void ExtractDialog::DoReplaceFile(const SelectedEntry& file) {
    if (file.isDirectory || file.path.empty()) return;

    // The title names the file that is overwritten in the archive.
    FileDialogRequest request;
    request.title = Wide(I18n::TrF("dialog_select_replacement", { { "name", NameOf(file.path) } }).c_str());
    request.filters.push_back(DialogFilter(I18n::Tr("dialog_filter_all_files"), L"*.*"));
    FileDialogs::Shared().Show(std::move(request),
                               [this, path = file.path](const std::wstring& source) { ReplaceFileWith(path, source); });
}

void ExtractDialog::ReplaceFileWith(const std::string& path, const std::wstring& source) {
    if (!m_manager) return;
    const std::string name = NameOf(path);

    std::vector<uint8_t> data;
    std::ifstream inFile{ fs::path(source), std::ios::binary | std::ios::ate };
    const auto fileSize = inFile.is_open() ? static_cast<std::streamoff>(inFile.tellg()) : std::streamoff{ -1 };
    if (fileSize >= 0) {
        inFile.seekg(0, std::ios::beg);
        data.resize(static_cast<size_t>(fileSize));
    }
    if (fileSize < 0 || (!data.empty() && !inFile.read(reinterpret_cast<char*>(data.data()), fileSize))) {
        Fail(I18n::Key("replace_failed"), name, "could not read " + PathUtils::WideToUtf8(source));
        return;
    }

    std::string writeError;
    if (!m_manager->WriteFile(m_manager->FindNodeByPath(path), data, &writeError)) {
        Fail(I18n::Key("replace_failed"), name, writeError);
        return;
    }
    if (m_statusBar) m_statusBar->Say({ I18n::Key("replace_done"), { { "name", name } } });
    LogFmt(m_log, "Info", "GGPKExplorer: replaced %s (%lld bytes)", path.c_str(), static_cast<long long>(data.size()));
    if (m_onReplaced) m_onReplaced(path, static_cast<int64_t>(data.size()));
}

void ExtractDialog::ChooseOutputFolder(const char* titleKey, FileDialogs::Chosen then) {
    FileDialogRequest request;
    request.mode = FileDialogRequest::Mode::Folder;
    request.title = Wide(I18n::Tr(titleKey));
    FileDialogs::Shared().Show(std::move(request), std::move(then));
}

void ExtractDialog::StartJob(std::vector<ExtractJob::Item> items, const std::wstring& outputDir,
                             const char* progressKey) {
    GGPK::Index* index = m_manager ? m_manager->GetIndex() : nullptr;
    if (!index) return;
    if (IsExtractRunning()) {
        if (m_statusBar) m_statusBar->Fail({ I18n::Key("extract_already_running"), {} });
        return;
    }
    PollJob();   // the outcome of the job before this one
    if (!m_job) m_job = std::make_unique<ExtractJob>();

    ExtractJob::Options options;
    options.outputDir = outputDir;
    options.readWorkers = ExtractJob::DefaultReadWorkers();
    m_progressLabel = LocText{ progressKey, {} };
    if (m_statusBar) m_statusBar->ClearMessage();

    auto onFinished = [this](const ExtractJob::Summary& s) {
        std::lock_guard<std::mutex> lock(m_endedMutex);
        m_ended = s;
    };
    if (!m_job->Start(*index, std::move(items), std::move(options), std::move(onFinished)) && m_statusBar)
        m_statusBar->Fail({ I18n::Key("extract_stopped"), { { "reason", "no thread could be started" } } });
}

void ExtractDialog::ExtractDirectoryFiltered() {
    if (!m_tree || m_extractOptions.targetDirPath.empty()) return;

    // The choices as they are now: the window may be opened again while the folder is chosen.
    std::set<std::string> includedExts;
    for (const auto& f : m_extractOptions.filters) {
        if (f.included)
            includedExts.insert(f.extension);
    }
    if (includedExts.empty()) {
        if (m_statusBar) m_statusBar->Fail({ I18n::Key("extract_nothing"), {} });
        return;
    }

    int64_t maxBytes = INT64_MAX;
    if (m_extractOptions.skipLargeFiles) {
        maxBytes = m_extractOptions.maxFileSize;
        switch (m_extractOptions.sizeUnit) {
            case 0: maxBytes *= 1024LL; break;
            case 1: maxBytes *= 1024LL * 1024LL; break;
            case 2: maxBytes *= 1024LL * 1024LL * 1024LL; break;
            default: break;
        }
    }

    ChooseOutputFolder(I18n::Key("dialog_output_dir_filtered"),
        [this, dir = m_extractOptions.targetDirPath, includedExts = std::move(includedExts), maxBytes](const std::wstring& folder) {
        // Gather files, applying extension and size filters. The paths are the tree's own node
        // strings: they stay put until the tree is cleared, which waits for the job.
        std::vector<ExtractJob::Item> files;
        const uint32_t prefixLen = static_cast<uint32_t>(ParentPrefixLen(dir));
        m_tree->ForEachFileUnder(dir, [&](const std::string& fullPath, const std::string& name, int64_t fileSize, void* nodePtr) {
            if (!nodePtr || fileSize > maxBytes || includedExts.count(FilterExtension(name)) == 0) return;
            files.push_back({ static_cast<GGPK::FileRecord*>(nodePtr), &fullPath,
                              fullPath.size() > prefixLen ? prefixLen : 0u });
        });
        if (files.empty()) {
            if (m_statusBar) m_statusBar->Fail({ I18n::Key("extract_nothing"), {} });
            return;
        }
        StartJob(std::move(files), folder, I18n::Key("progress_extracting_filtered"));
    });
}

void ExtractDialog::DoExtractSelected(const std::vector<SelectedEntry>& entries) {
    if (!m_tree || entries.empty()) return;

    std::vector<std::string> paths;
    paths.reserve(entries.size());
    for (const auto& entry : entries) paths.push_back(entry.path);

    ChooseOutputFolder(I18n::Key("dialog_output_dir"), [this, paths = std::move(paths)](const std::wstring& folder) {
        // Selected files and the files under selected folders. Each file once: the first selected
        // entry that holds it decides its output folder, and a folder comes before what it holds.
        std::vector<ExtractJob::Item> files;
        std::unordered_set<void*> added;
        for (const std::string& selected : paths) {
            const uint32_t stripLen = static_cast<uint32_t>(ParentPrefixLen(selected));

            // A selected file walks to itself: the visitor hands out the tree node's own path
            // string, which stays put while the job runs.
            m_tree->ForEachFileUnder(selected,
                [&](const std::string& fp, const std::string& /*nm*/, int64_t, void* np) {
                    if (!np || !added.insert(np).second) return;
                    files.push_back({ static_cast<GGPK::FileRecord*>(np), &fp,
                                      fp.size() > stripLen ? stripLen : 0u });
                });
        }
        if (files.empty()) {
            if (m_statusBar) m_statusBar->Fail({ I18n::Key("extract_nothing"), {} });
            return;
        }
        StartJob(std::move(files), folder, I18n::Key("progress_extracting_selected"));
    });
}

} // namespace GGPKExp
