#include "AocParser.h"

#include <string_view>

namespace GGPKExp { namespace Parsers {

namespace {

// The block a body belongs to when it is one the model view reads: a top-level block, or a
// block directly inside the top-level `client`.
std::string_view ModelBlock(const std::vector<std::string_view>& open) {
    if (open.size() == 1) return open[0];
    if (open.size() == 2 && open[0] == "client") return open[1];
    return {};
}

} // anonymous namespace

AocFile ParseAoc(const std::vector<AocLine>& lines) {
    AocFile out;
    std::vector<std::string_view> open;   // names of the open blocks, outermost first
    std::string_view pendingName;         // a block name whose '{' has not come yet
    int bodyIndent = 0;                   // indent of the current block's own lines
    bool bodyStarted = false;

    const auto warn = [&out](const char* what, std::size_t lineNumber) {
        if (out.warning.empty())
            out.warning = std::string(what) + " at line " + std::to_string(lineNumber);
    };

    for (const AocLine& line : lines) {
        switch (line.kind) {
        case AocLine::Kind::Empty:
            break;

        case AocLine::Kind::HeaderKV:
            if (line.key == "extends" && open.empty() && !line.value.empty())
                out.parents.push_back(line.value);
            break;

        case AocLine::Kind::BlockOpen:
            pendingName = line.key;
            break;

        case AocLine::Kind::BraceOpen:
            open.push_back(pendingName);
            pendingName = {};
            bodyStarted = false;
            break;

        case AocLine::Kind::BlockClose:
            if (open.empty()) warn("'}' without a block", line.lineNumber);
            else              open.pop_back();
            pendingName = {};
            bodyStarted = false;
            break;

        case AocLine::Kind::Property: {
            // A line indented below another belongs to that one (`skin = ...` followed by its
            // material overrides): only the block's own lines count.
            if (!bodyStarted || line.indent <= bodyIndent) {
                bodyStarted = true;
                bodyIndent = line.indent;
            } else {
                break;
            }
            // Several `skin` lines: the first is the body, the others are parts worn on it.
            const std::string_view block = ModelBlock(open);
            if (block == "SkinMesh" && line.key == "skin" && !out.hasSkin) {
                out.hasSkin = true;
                out.skinPath = line.value;
            } else if (block == "ClientAnimationController" && line.key == "skeleton" && !out.hasSkeleton) {
                out.hasSkeleton = true;
                out.skeletonPath = line.value;
            }
            break;
        }
        }
    }

    if (!open.empty())
        warn(("block '" + std::string(open.back()) + "' is not closed").c_str(),
             lines.empty() ? 0 : lines.back().lineNumber);
    return out;
}

}} // namespace GGPKExp::Parsers
