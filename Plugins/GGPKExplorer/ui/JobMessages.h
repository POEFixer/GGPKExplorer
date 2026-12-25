// Plugins/GGPKExplorer/ui/JobMessages.h
// What the status bar says once an extraction or a Save As ended. No ImGui, no PluginSDK.h:
// tests/UiLogicTests.cpp checks it.
#pragma once
#include "../core/ExtractJob.h"
#include "UiTextCore.h"

namespace GGPKExp::JobMessages {

// As I18n::Key: marks a literal as a key of lang/en.json for tools/plugin_i18n/gen.py.
constexpr const char* Key(const char* key) { return key; }

struct Outcome {
    LocText text;
    bool failed = false;
};

inline std::string Count(size_t n) { return Num("%zu", n); }

inline Outcome Extraction(const ExtractJob::Summary& s) {
    if (!s.fatalError.empty()) return { { Key("extract_stopped"), { { "reason", s.fatalError } } }, true };
    const std::string written = Count(s.written), total = Count(s.total);
    if (s.cancelled) return { { Key("extract_cancelled"), { { "written", written }, { "total", total } } } };
    if (s.failed > 0)
        return { { Key("extract_done_failed"),
                   { { "written", written }, { "total", total }, { "failed", Count(s.failed) },
                     { "error", s.sampleErrors.empty() ? std::string("?") : s.sampleErrors.front() } } },
                 true };
    return { { Key("extract_done"), { { "written", written }, { "total", total } } } };
}

inline Outcome SaveAs(const ExtractJob::Summary& s, const std::string& format) {
    if (!s.fatalError.empty())
        return { { Key("save_as_stopped"), { { "format", format }, { "reason", s.fatalError } } }, true };
    const std::string written = Count(s.written), total = Count(s.total);
    if (s.cancelled)
        return { { Key("save_as_cancelled"), { { "format", format }, { "written", written }, { "total", total } } } };
    if (s.failed > 0)
        return { { Key("save_as_done_failed"),
                   { { "format", format }, { "written", written }, { "total", total }, { "failed", Count(s.failed) },
                     { "error", s.sampleErrors.empty() ? std::string("?") : s.sampleErrors.front() } } },
                 true };
    if (s.skipped > 0)   // a table the schema does not know
        return { { Key("save_as_done_skipped"),
                   { { "format", format }, { "written", written }, { "total", total }, { "skipped", Count(s.skipped) } } },
                 s.written == 0 };
    return { { Key("save_as_done"), { { "format", format }, { "written", written }, { "total", total } } } };
}

} // namespace GGPKExp::JobMessages
