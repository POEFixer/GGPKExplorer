#include "AocResolver.h"

#include "AocParser.h"
#include "AocTokenizer.h"

#include <cctype>
#include <unordered_set>
#include <utility>

namespace GGPKExp { namespace Parsers {

namespace {

constexpr int kMaxDepth = 16;

std::string NormalizePath(const std::string& p) {
    std::string out;
    out.reserve(p.size());
    for (char c : p) {
        if (c == '\\') out.push_back('/');
        else out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    return out;
}

// The roots of every chain. They declare empty blocks only.
bool IsRootParent(const std::string& normalized) {
    return normalized == "nothing" || normalized == "metadata/parent";
}

class Walk {
public:
    Walk(const std::string& leafPath, const AocReadFile& readFile, AocModelRefs& refs)
        : m_readFile(readFile), m_refs(refs) {
        // Archives of the time before PoE2 1.0 hold both kinds, and only their .aoc files have the
        // model blocks.
        if (leafPath.ends_with(".aoc")) std::swap(m_extension, m_otherExtension);
    }

    void Visit(const AocFile& file, const std::string& path, int depth) {
        // Broken blocks matter only where they may have hidden a line.
        if (!file.warning.empty() && !(file.hasSkin && file.hasSkeleton))
            m_refs.warnings.push_back(path + ": " + file.warning);
        if (!m_hasSkin && file.hasSkin) {
            m_hasSkin = true;
            m_refs.skinPath = file.skinPath;
        }
        if (!m_hasSkeleton && file.hasSkeleton) {
            m_hasSkeleton = true;
            m_refs.skeletonPath = file.skeletonPath;
        }
        m_onChain.insert(path);
        for (const std::string& parent : file.parents) {
            if (m_hasSkin && m_hasSkeleton) break;
            VisitParent(parent, depth + 1);
        }
        m_onChain.erase(path);
    }

private:
    void VisitParent(const std::string& name, int depth) {
        const std::string norm = NormalizePath(name);
        if (IsRootParent(norm)) return;
        if (depth > kMaxDepth) {
            m_refs.warnings.push_back("the extends chain is deeper than " + std::to_string(kMaxDepth) +
                                      " files, cut at '" + name + "'");
            return;
        }

        for (const std::string& path : { norm + m_extension, norm + m_otherExtension, norm }) {
            if (m_onChain.count(path)) {
                m_refs.warnings.push_back("the extends chain comes back to " + path);
                return;
            }
            if (m_done.count(path)) return;   // a parent two files share: already asked

            Result<AocFileBytes> file = m_readFile(path);
            if (!file) {
                m_refs.warnings.push_back("parent " + path + " cannot be read: " + file.error);
                return;
            }
            if (!file.value.found) continue;

            m_done.insert(path);
            const auto lines = TokenizeAoc(file.value.bytes.data(), file.value.bytes.size());
            if (!lines) {
                m_refs.warnings.push_back("parent " + path + " cannot be read: " + lines.error);
                return;
            }
            Visit(ParseAoc(lines.value), path, depth);
            return;
        }
        m_refs.warnings.push_back("parent '" + name + "' is not in the archive");
    }

    const AocReadFile& m_readFile;
    AocModelRefs&      m_refs;
    const char*        m_extension = ".ao";
    const char*        m_otherExtension = ".aoc";
    bool               m_hasSkin = false;
    bool               m_hasSkeleton = false;
    std::unordered_set<std::string> m_onChain;   // the files between the leaf and here
    std::unordered_set<std::string> m_done;      // every parent read so far
};

} // anonymous namespace

AocModelRefs ResolveModelRefs(const AocFile& leaf, const std::string& leafPath,
                              const AocReadFile& readFile) {
    AocModelRefs refs;
    const std::string path = NormalizePath(leafPath);
    Walk(path, readFile, refs).Visit(leaf, path, 0);
    return refs;
}

}} // namespace GGPKExp::Parsers
