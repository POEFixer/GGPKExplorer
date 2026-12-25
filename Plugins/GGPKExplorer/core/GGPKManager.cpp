#include "GGPKManager.h"
#include "QualityTextures.h"
#include "GGPK.h"
#include "BundledGGPK.h"
#include "Index.h"
#include "TreeNode.h"
#include "DriveBundleFactory.h"
#include "FileAccess.h"
#include "Oodle.h"
#include <Windows.h>
#include <filesystem>
#include <algorithm>
#include <cstring>

namespace fs = std::filesystem;

namespace GGPKExp {

namespace {

// Folds A-Z only, as the index does before it hashes a path.
bool EqualsAsciiNoCase(const std::string& a, const std::string& b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        if (GGPK::NameHash::AsciiLower(static_cast<uint8_t>(a[i])) !=
            GGPK::NameHash::AsciiLower(static_cast<uint8_t>(b[i])))
            return false;
    }
    return true;
}

std::string AsciiLowerCopy(std::string s) {
    for (auto& c : s) c = static_cast<char>(GGPK::NameHash::AsciiLower(static_cast<uint8_t>(c)));
    return s;
}

} // namespace

GGPKManager::GGPKManager() = default;

GGPKManager::~GGPKManager() {
    Close();
}

Result<void> GGPKManager::Open(const std::string& path) {
    Close();

    try {
        const fs::path fsPath = GGPK::Utf8Path(path).lexically_normal();
        const std::string normalised = GGPK::PathToUtf8(fsPath);

        const std::string lower = AsciiLowerCopy(normalised);

        if (lower.ends_with(".ggpk")) {
            if (!fs::exists(fsPath))
                return Result<void>::Fail("File not found: " + normalised);

            m_bundledGgpk = std::make_unique<GGPK::BundledGGPK>(normalised, true);
            m_mode = SourceMode::StandaloneGGPK;
            m_openedPath = normalised;
            BuildTreeFromIndex(*m_bundledGgpk->GetIndex(), {});
            return Result<void>::Ok();
        }

        if (lower.ends_with("_.index.bin") && fs::exists(fsPath)) {
            const std::string bundles2Folder = GGPK::PathToUtf8(fsPath.parent_path());
            auto factory = std::make_unique<GGPK::DriveBundleFactory>(bundles2Folder);
            m_index = std::make_unique<GGPK::Index>(normalised, true, std::move(factory));
            m_mode = SourceMode::SteamBundles;
            m_openedPath = normalised;
            BuildTreeFromIndex(*m_index, bundles2Folder);
            return Result<void>::Ok();
        }

        // The folder of a Steam or Epic installation.
        if (!fs::is_directory(fsPath))
            return Result<void>::Fail("Path is not a directory or .ggpk file: " + normalised);

        const fs::path bundles2Path = fsPath / "Bundles2";
        const fs::path indexPath = bundles2Path / "_.index.bin";
        if (!fs::exists(indexPath))
            return Result<void>::Fail("Cannot find Bundles2/_.index.bin in: " + normalised);

        auto factory = std::make_unique<GGPK::DriveBundleFactory>(GGPK::PathToUtf8(bundles2Path));
        m_index = std::make_unique<GGPK::Index>(GGPK::PathToUtf8(indexPath), true, std::move(factory));
        m_mode = SourceMode::SteamBundles;
        m_openedPath = normalised;
        BuildTreeFromIndex(*m_index, GGPK::PathToUtf8(bundles2Path));
        return Result<void>::Ok();

    } catch (const std::exception& ex) {
        Close();
        return Result<void>::Fail(ex.what());
    } catch (...) {
        Close();
        return Result<void>::Fail("Unknown error while opening the game files");
    }
}

void GGPKManager::Close() {
    {
        std::unique_lock<std::shared_mutex> lock(m_textureLock);
        m_quality.reset();   // reads through the archive closed below
    }
    m_tree = std::make_shared<FileTree>();
    m_bundledGgpk.reset();
    m_index.reset();
    m_mode = SourceMode::None;
    m_openedPath.clear();
    m_hasPendingWrites.store(false);
}

GGPK::Index* GGPKManager::GetIndex() const {
    if (m_bundledGgpk) return m_bundledGgpk->GetIndex();
    return m_index.get();
}

void GGPKManager::TrimReadCache() const {
    if (GGPK::Index* index = GetIndex())
        index->TrimReadCache();
}

// The hash finds the record; comparing its path rules out a hash collision, a trailing '/' (the hash
// ignores it) and a record without a parsed path (BuildTree leaves those out of the tree).
void* GGPKManager::FindNodeByPath(const std::string& path) const {
    GGPK::Index* index = GetIndex();
    if (!index || path.empty()) return nullptr;
    GGPK::FileRecord* record = index->TryGetFile(path);
    if (!record) return nullptr;
    const std::string& recordPath = record->GetPath();
    if (recordPath.empty() || !EqualsAsciiNoCase(recordPath, path)) return nullptr;
    return record;
}

void GGPKManager::ForEachFile(
    const std::function<bool(const std::string& fullPath, int64_t fileSize, void* nodePtr)>& visitor) const {
    const auto visit = [&visitor](const FileEntry& entry) {
        return entry.isDirectory || !entry.nodePtr || visitor(entry.fullPath, entry.Size(), entry.nodePtr);
    };
    WalkEntries(m_tree->root, visit);
}

Result<std::vector<uint8_t>> GGPKManager::ReadFile(void* nodePtr) const {
    if (!nodePtr)
        return Result<std::vector<uint8_t>>::Fail("Null node pointer");
    if (!IsOpen())
        return Result<std::vector<uint8_t>>::Fail("No source mode active");

    try {
        auto* record = static_cast<GGPK::FileRecord*>(nodePtr);
        auto data = record->Read();
        return Result<std::vector<uint8_t>>::Ok(std::move(data));
    } catch (const std::exception& ex) {
        return Result<std::vector<uint8_t>>::Fail(std::string("Read error: ") + ex.what());
    } catch (...) {
        return Result<std::vector<uint8_t>>::Fail("Unknown read error");
    }
}

int64_t GGPKManager::GetFileSize(void* nodePtr) {
    return nodePtr ? static_cast<GGPK::FileRecord*>(nodePtr)->GetSize() : -1;
}

std::string GGPKManager::GetFilePath(void* nodePtr) {
    return nodePtr ? static_cast<GGPK::FileRecord*>(nodePtr)->GetPath() : std::string();
}

Result<std::vector<uint8_t>> GGPKManager::ReadTexture(const std::string& ddsPath) const {
    std::shared_lock<std::shared_mutex> lock(m_textureLock);
    if (!m_quality) return Result<std::vector<uint8_t>>::Fail("No source mode active");
    // In the main index (UI textures, an older archive, a file replaced here) it is the file.
    if (void* node = FindNodeByPath(ddsPath)) return ReadFile(node);
    return m_quality->Read(ddsPath);
}

Result<std::vector<uint8_t>> GGPKManager::ReadSmallTexture(const std::string& ddsPath) const {
    // 28 bytes about the streamed file, then the small copy as a .dds of its own.
    constexpr size_t kPrefix = 28;
    void* node = FindNodeByPath(ddsPath + ".header");
    if (!node) return Result<std::vector<uint8_t>>::Fail(ddsPath + ".header is not in the archive");
    auto r = ReadFile(node);
    if (!r) return r;
    if (r.value.size() < kPrefix + 4 || std::memcmp(r.value.data() + kPrefix, "DDS ", 4) != 0)
        return Result<std::vector<uint8_t>>::Fail(ddsPath + ".header holds no texture");
    r.value.erase(r.value.begin(), r.value.begin() + kPrefix);
    return r;
}

bool GGPKManager::WriteFile(void* nodePtr, const std::vector<uint8_t>& data, std::string* error) {
    if (!nodePtr) {
        if (error) *error = "Null node pointer";
        return false;
    }

    try {
        auto* record = static_cast<GGPK::FileRecord*>(nodePtr);
        record->Write(data, false);   // false: the index is saved by FlushWrites
        m_hasPendingWrites.store(true);
        m_writeCount.fetch_add(1);
        return true;
    } catch (const std::exception& ex) {
        if (error) *error = ex.what();
        return false;
    } catch (...) {
        if (error) *error = "Unknown write error";
        return false;
    }
}

bool GGPKManager::FlushWrites(std::string* error) {
    if (!m_hasPendingWrites.load())
        return true;

    // Cleared before saving: a write that lands while the save runs sets it again (and is
    // saved next time) instead of being forgotten.
    m_hasPendingWrites.store(false);
    try {
        switch (m_mode) {
        case SourceMode::StandaloneGGPK:
            m_bundledGgpk->SaveIndex();
            break;

        case SourceMode::SteamBundles:
            m_index->Save();
            break;

        default:
            if (error) *error = "No source mode active";
            return false;
        }
        return true;
    } catch (const std::exception& ex) {
        m_hasPendingWrites.store(true);
        if (error) *error = ex.what();
        return false;
    } catch (...) {
        m_hasPendingWrites.store(true);
        if (error) *error = "Unknown error while saving";
        return false;
    }
}

namespace {

// Moves the library's folder `dir` into `folder` (whose path is set): each node becomes a
// FileEntry and is freed right away, so the two trees never stand in memory together.
void AddChildren(FileTree& tree, FileEntry& folder, GGPK::DirectoryNode& dir) {
    auto& nodes = dir.GetChildren();
    std::sort(nodes.begin(), nodes.end(), [](const auto& a, const auto& b) {
        if (a->IsDirectory() != b->IsDirectory()) return a->IsDirectory();
        return a->GetName() < b->GetName();
    });

    folder.children.reserve(nodes.size());
    for (auto& node : nodes) {
        FileEntry& entry = folder.children.emplace_back();
        entry.name = node->GetName();
        entry.fullPath = folder.fullPath.empty() ? entry.name : folder.fullPath + "/" + entry.name;
        if (node->IsDirectory()) {
            entry.isDirectory = true;
            ++tree.dirCount;
            AddChildren(tree, entry, static_cast<GGPK::DirectoryNode&>(*node));
        } else if (GGPK::FileRecord* record = static_cast<GGPK::FileNode&>(*node).GetRecord()) {
            entry.nodePtr = record;
            entry.SetSize(record->GetSize());
            ++tree.fileCount;
            tree.totalSize += record->GetSize();
        }
        node.reset();
    }
}

} // namespace

void GGPKManager::BuildTreeFromIndex(GGPK::Index& index, const std::string& bundles2Folder) {
    auto tree = std::make_shared<FileTree>();
    if (const std::unique_ptr<GGPK::DirectoryNode> nodes = index.BuildTree(true))
        AddChildren(*tree, tree->root, *nodes);
    m_tree = std::move(tree);

    // The archive is complete: from here on ReadTexture works.
    auto open = m_bundledGgpk
        ? QualityTextures::InsideGgpk(*m_bundledGgpk->GetGGPK())
        : QualityTextures::OnDisk(bundles2Folder);
    std::unique_lock<std::shared_mutex> lock(m_textureLock);
    m_quality = std::make_unique<QualityTextures>(std::move(open));
}

bool GGPKManager::InitOodle() {
    if (GGPK::Oodle::IsLoaded())
        return true;

    wchar_t exePathBuf[MAX_PATH]{};
    DWORD len = GetModuleFileNameW(NULL, exePathBuf, MAX_PATH);
    if (len == 0 || len >= MAX_PATH)
        return false;

    auto oodlePath = fs::path(exePathBuf).parent_path() / "Resources" / "smoother" / "oo2core.dll";
    std::error_code ec;
    if (!fs::exists(oodlePath, ec))
        return false;

    try {
        GGPK::Oodle::LoadDll(oodlePath.wstring());
    } catch (...) {
        return false;
    }

    return GGPK::Oodle::IsLoaded();
}

} // namespace GGPKExp
