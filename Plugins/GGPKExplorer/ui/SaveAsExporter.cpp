#include "SaveAsExporter.h"

#include "../core/GGPKManager.h"
#include "../core/VirtualTree.h"
#include "../core/DatSchema.h"     // ExtractTableName, SchemaTable
#include "../core/DatExport.h"
#include "../core/ImageExport.h"
#include "../core/PathUtils.h"
#include "FileDialogs.h"
#include "JobMessages.h"
#include "QuickMatch.h"            // AsciiLowered
#include "UiText.h"

#include <cstdio>
#include <unordered_set>

namespace GGPKExp {

const char* SaveAsExporter::RequiredExt(SaveFormat fmt) {
    switch (fmt) {
    case SaveFormat::Json: case SaveFormat::Csv: return ".datc64";
    case SaveFormat::Dds:  case SaveFormat::Png: return ".dds";
    }
    return "";
}
const wchar_t* SaveAsExporter::OutExtW(SaveFormat fmt) {
    switch (fmt) {
    case SaveFormat::Json: return L".json";
    case SaveFormat::Csv:  return L".csv";
    case SaveFormat::Dds:  return L".dds";
    case SaveFormat::Png:  return L".png";
    }
    return L"";
}
const char* SaveAsExporter::FormatName(SaveFormat fmt) {
    switch (fmt) {
    case SaveFormat::Json: return "JSON";
    case SaveFormat::Csv:  return "CSV";
    case SaveFormat::Dds:  return "DDS";
    case SaveFormat::Png:  return "PNG";
    }
    return "";
}

// The selection's files of the format's source type, each once. The paths are the tree
// nodes' own strings (a selected file walks to itself): they stay put while the job runs.
std::vector<ExtractJob::Item> SaveAsExporter::CollectTargets(SaveFormat fmt,
                                                             const std::vector<std::string>& selection) const {
    std::vector<ExtractJob::Item> out;
    const char* needExt = RequiredExt(fmt);
    std::unordered_set<void*> seen;
    for (const std::string& selected : selection) {
        m_tree->ForEachFileUnder(selected,
            [&](const std::string& fullPath, const std::string& name, int64_t /*size*/, void* nodePtr) {
                if (nodePtr && AsciiLowered(name).ends_with(needExt) && seen.insert(nodePtr).second)
                    out.push_back({ static_cast<GGPK::FileRecord*>(nodePtr), &fullPath, 0 });
            });
    }
    return out;
}

void SaveAsExporter::SaveSelectionAs(SaveFormat fmt, const std::vector<SelectedEntry>& selection) {
    if (!m_manager || !m_tree || selection.empty()) return;

    std::vector<std::string> paths;
    paths.reserve(selection.size());
    for (const auto& entry : selection) paths.push_back(entry.path);

    const auto nothingToDo = [this, fmt] {
        if (m_statusBar)
            m_statusBar->Fail({ I18n::Key("save_as_nothing"), { { "format", FormatName(fmt) },
                                                                { "ext", RequiredExt(fmt) } } });
    };
    if (CollectTargets(fmt, paths).empty()) return nothingToDo();

    // One selected file: its new name. More files, or a folder: the folder they go to.
    const bool singleFile = selection.size() == 1 && !selection.front().isDirectory;
    FileDialogRequest request;
    if (singleFile) {
        const std::wstring ext = OutExtW(fmt);
        request.mode = FileDialogRequest::Mode::Save;
        request.title = Wide(I18n::Tr("dialog_save_as"));
        request.fileName = PathUtils::FromUtf8(paths.front()).stem().wstring() + ext;
        request.defaultExtension = ext.substr(1);
        request.filters = { DialogFilter(I18n::TrF("dialog_filter_ext_files", { { "ext", FormatName(fmt) } }), L"*" + ext),
                            DialogFilter(I18n::Tr("dialog_filter_all_files"), L"*.*") };
    } else {
        request.mode = FileDialogRequest::Mode::Folder;
        request.title = Wide(I18n::Tr("dialog_output_folder"));
    }

    // The files are looked up when the answer is there: the archive may have been opened anew.
    FileDialogs::Shared().Show(std::move(request),
        [this, fmt, singleFile, nothingToDo, paths = std::move(paths)](const std::wstring& target) {
            std::vector<ExtractJob::Item> targets = CollectTargets(fmt, paths);
            if (targets.empty()) return nothingToDo();
            RunExport(fmt, std::move(targets), target, singleFile);
        });
}

std::optional<JobProgress> SaveAsExporter::Progress() const {
    if (!IsRunning()) return std::nullopt;
    return JobProgress{ { I18n::Key("progress_save_as"), { { "format", m_format } } }, m_job->Done(), m_job->Total() };
}

void SaveAsExporter::PollJob() {
    std::optional<ExtractJob::Summary> ended;
    {
        std::lock_guard<std::mutex> lock(m_endedMutex);
        ended.swap(m_ended);
    }
    if (!ended) return;
    const ExtractJob::Summary& s = *ended;

    const JobMessages::Outcome outcome = JobMessages::SaveAs(s, m_format);
    if (m_statusBar) {
        if (outcome.failed) m_statusBar->Fail(outcome.text);
        else m_statusBar->Say(outcome.text);
    }

    if (!m_log) return;
    char buf[512];
    if (!s.fatalError.empty()) {
        snprintf(buf, sizeof(buf), "GGPKExplorer: Save As %s stopped: %s", m_format, s.fatalError.c_str());
        m_log("Error", buf);
    }
    snprintf(buf, sizeof(buf), "GGPKExplorer: Save As %s - %zu written, %zu skipped (no schema), %zu failed%s",
             m_format, s.written, s.skipped, s.failed, s.cancelled ? ", cancelled" : "");
    m_log("Info", buf);
    for (const auto& error : s.sampleErrors) {
        snprintf(buf, sizeof(buf), "GGPKExplorer: Save As %s failed: %s", m_format, error.c_str());
        m_log("Error", buf);
    }
}

void SaveAsExporter::RunExport(SaveFormat fmt, std::vector<ExtractJob::Item> targets,
                               const std::wstring& target, bool singleFile) {
    GGPK::Index* index = m_manager->GetIndex();
    if (!index) return;
    if (IsRunning()) {
        if (m_statusBar) m_statusBar->Fail({ I18n::Key("save_as_already_running"), {} });
        return;
    }
    PollJob();   // the outcome of the export before this one
    if (!m_job) m_job = std::make_unique<ExtractJob>();
    m_format = FormatName(fmt);

    // The schema of this run: the game data may replace m_schema meanwhile (the old one stays
    // alive, GGPKExplorer keeps every schema it loaded).
    DatSchema* schema = m_schema;

    ExtractJob::Options options;
    if (singleFile) {
        options.singleOutput = target;
    } else {
        options.outputDir = target;
        options.replaceExtension = OutExtW(fmt);
    }
    options.readWorkers = ExtractJob::DefaultReadWorkers();
    options.convertWorkers = ExtractJob::DefaultConvertWorkers();
    // Two queues here (read -> convert -> write) and a converted table can be several times
    // its DAT: half the extraction's bound each keeps the whole job's memory alike.
    options.queueBytes = 128u * 1024 * 1024;

    using Outcome = ExtractJob::Outcome;
    switch (fmt) {
    case SaveFormat::Json:
    case SaveFormat::Csv: {
        const bool json = fmt == SaveFormat::Json;
        options.convert = [schema, json](const ExtractJob::Item& item, std::vector<uint8_t>& bytes,
                                         std::string& why) -> Outcome {
            if (bytes.empty()) { why = "empty file"; return Outcome::Fail; }
            if (!schema || !schema->IsLoaded()) { why = "no schema"; return Outcome::Skip; }
            std::vector<uint8_t> out;
            std::string err;
            const std::string table = ExtractTableName(*item.path);
            const bool ok = json ? DatExport::ConvertBytesToJsonBytes(bytes, table, *schema, out, &err)
                                 : DatExport::ConvertBytesToCsvBytes(bytes, table, *schema, out, &err);
            if (ok) {
                bytes = std::move(out);
                return Outcome::Write;
            }
            why = err;
            // A table the schema does not know is skipped, never a failure.
            return err.rfind("no schema", 0) == 0 ? Outcome::Skip : Outcome::Fail;
        };
        break;
    }
    case SaveFormat::Png:
        options.convert = [](const ExtractJob::Item& /*item*/, std::vector<uint8_t>& bytes,
                             std::string& why) -> Outcome {
            if (bytes.empty()) { why = "empty file"; return Outcome::Fail; }
            std::vector<uint8_t> png;
            if (!ImageExport::DdsBytesToPngBytes(bytes, png, &why)) return Outcome::Fail;
            bytes = std::move(png);
            return Outcome::Write;
        };
        break;
    case SaveFormat::Dds:
        break;   // the file as it is (an empty one is written empty, as an extraction)
    }

    if (m_statusBar) m_statusBar->ClearMessage();
    auto onFinished = [this](const ExtractJob::Summary& s) {
        std::lock_guard<std::mutex> lock(m_endedMutex);
        m_ended = s;
    };
    if (!m_job->Start(*index, std::move(targets), std::move(options), std::move(onFinished)) && m_statusBar)
        m_statusBar->Fail({ I18n::Key("save_as_stopped"), { { "format", m_format },
                                                            { "reason", "no thread could be started" } } });
}

} // namespace GGPKExp
