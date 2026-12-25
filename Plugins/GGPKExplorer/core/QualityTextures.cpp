#include "QualityTextures.h"

#include "Bundle.h"
#include "FileAccess.h"
#include "GGPK.h"
#include "NameHash.h"

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <limits>
#include <string_view>

namespace GGPKExp {

// ---------------------------------------------------------------------------
// QualityIndex
// ---------------------------------------------------------------------------

namespace {

class Cursor {
public:
    Cursor(const uint8_t* data, size_t size) : m_data(data), m_left(size) {}

    template <typename T>
    bool Take(T& out) {
        if (m_left < sizeof(T)) return false;
        std::memcpy(&out, m_data, sizeof(T));
        m_data += sizeof(T);
        m_left -= sizeof(T);
        return true;
    }
    bool TakeText(size_t length, std::string& out) {
        if (m_left < length) return false;
        out.assign(reinterpret_cast<const char*>(m_data), length);
        m_data += length;
        m_left -= length;
        return true;
    }
    size_t Left() const { return m_left; }

private:
    const uint8_t* m_data;
    size_t         m_left;
};

constexpr size_t kMinBundleRecord = 8;    // an empty path
constexpr size_t kFileRecord      = 20;

// A bundle path comes from a file and is joined to the Bundles2 folder: it must not be able to
// name anything else (a drive, a share, the root of a drive, a parent folder).
bool StaysInFolder(std::string_view path) {
    if (path.empty() || path.front() == '/' || path.front() == '\\') return false;
    if (path.find_first_of(std::string_view(":\0", 2)) != path.npos) return false;
    for (;;) {
        const size_t end = path.find_first_of("/\\");
        if (path.substr(0, end) == "..") return false;
        if (end == path.npos) return true;
        path.remove_prefix(end + 1);
    }
}

} // namespace

Result<QualityIndex> QualityIndex::Parse(const uint8_t* data, size_t size) {
    const auto damaged = [](const char* what) {
        return Result<QualityIndex>::Fail(std::string("texture index: ") + what);
    };

    QualityIndex out;
    Cursor in(data, size);

    // Every count is checked against the bytes left before it sizes anything.
    uint32_t bundles = 0;
    if (!in.Take(bundles) || bundles > in.Left() / kMinBundleRecord) return damaged("bad bundle count");
    out.m_bundles.resize(bundles);
    for (auto& path : out.m_bundles) {
        uint32_t length = 0, uncompressed = 0;
        if (!in.Take(length) || !in.TakeText(length, path) || !in.Take(uncompressed))
            return damaged("bundle list cut short");
        if (!StaysInFolder(path)) return damaged("bad bundle path");
    }

    uint32_t files = 0;
    if (!in.Take(files) || files > in.Left() / kFileRecord) return damaged("bad file count");
    out.m_files.resize(files);
    for (auto& f : out.m_files) {
        uint32_t offset = 0, length = 0;
        if (!in.Take(f.hash) || !in.Take(f.bundle) || !in.Take(offset) || !in.Take(length))
            return damaged("file list cut short");
        constexpr uint32_t kMax = static_cast<uint32_t>((std::numeric_limits<int32_t>::max)());
        if (f.bundle >= bundles || offset > kMax || length > kMax) return damaged("bad file record");
        f.offset = static_cast<int32_t>(offset);
        f.size   = static_cast<int32_t>(length);
    }
    std::sort(out.m_files.begin(), out.m_files.end(),
              [](const File& a, const File& b) { return a.hash < b.hash; });
    return Result<QualityIndex>::Ok(std::move(out));
}

bool QualityIndex::Find(const std::string& path, Location& out) const {
    const uint64_t hash = GGPK::NameHash::ComputeHash(path, /*useMurmur*/ true);
    const auto it = std::lower_bound(m_files.begin(), m_files.end(), hash,
                                     [](const File& f, uint64_t h) { return f.hash < h; });
    if (it == m_files.end() || it->hash != hash) return false;
    out = { m_bundles[it->bundle] + ".bundle.bin", it->offset, it->size };
    return true;
}

// ---------------------------------------------------------------------------
// QualityTextures
// ---------------------------------------------------------------------------

QualityTextures::OpenBundle QualityTextures::InsideGgpk(GGPK::GGPKFile& ggpk) {
    return [&ggpk](const std::string& path) -> std::unique_ptr<GGPK::Bundle> {
        GGPK::GGPKTreeNode* bundles2 = ggpk.GetRoot()->FindChild("Bundles2");
        GGPK::GGPKTreeNode* node = bundles2 ? bundles2->FindByPath(path) : nullptr;
        if (!node || node->isDirectory) return nullptr;
        return std::make_unique<GGPK::Bundle>(ggpk, node->dataOffset, node->dataLength);
    };
}

QualityTextures::OpenBundle QualityTextures::OnDisk(std::string bundles2Folder) {
    return [folder = std::move(bundles2Folder)](const std::string& path) -> std::unique_ptr<GGPK::Bundle> {
        const std::filesystem::path base = GGPK::Utf8Path(folder).lexically_normal();
        const std::filesystem::path file = (base / GGPK::Utf8Path(path)).lexically_normal();
        // Compared by component, before the file system is asked: a share would be contacted.
        const std::filesystem::path inside = file.lexically_relative(base);
        if (inside.empty() || *inside.begin() == "..") return nullptr;
        std::error_code ec;
        if (!std::filesystem::is_regular_file(file, ec)) return nullptr;
        return std::make_unique<GGPK::Bundle>(GGPK::PathToUtf8(file), nullptr, GGPK::OpenMode::ReadOnly);
    };
}

void QualityTextures::LoadIndexes() {
    const char* const names[] = { "_.index.high.bin", "_.index.low.bin" };
    for (size_t i = 0; i < m_levels.size(); ++i) {
        try {
            const auto bundle = m_open(names[i]);
            if (!bundle) continue;
            const std::vector<uint8_t> data = bundle->ReadAll();
            auto parsed = QualityIndex::Parse(data.data(), data.size());
            if (parsed) m_levels[i] = std::move(parsed.value);
            else        m_error = parsed.error;
        } catch (const std::exception& e) {
            m_error = std::string(names[i]) + ": " + e.what();
        }
    }
}

Result<std::vector<uint8_t>> QualityTextures::Read(const std::string& path) {
    using Bytes = Result<std::vector<uint8_t>>;
    std::call_once(m_once, [this] { LoadIndexes(); });

    // An installation can lack the bundles of a level its index lists: then the next one.
    std::string error = m_error.empty() ? path + " is not in the archive" : m_error;
    for (const QualityIndex& level : m_levels) {
        QualityIndex::Location at;
        if (!level.Find(path, at)) continue;
        try {
            if (const auto bundle = m_open(at.bundle)) return Bytes::Ok(bundle->Read(at.offset, at.size));
            error = at.bundle + " is not installed";
        } catch (const std::exception& e) {
            error = at.bundle + ": " + e.what();
        }
    }
    return Bytes::Fail(std::move(error));
}

} // namespace GGPKExp
