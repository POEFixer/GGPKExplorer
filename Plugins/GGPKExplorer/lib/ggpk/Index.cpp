#include "Index.h"
#include "DriveBundleFactory.h"
#include "TreeNode.h"
#include "GGPKHost.h"
#include <algorithm>
#include <cstring>
#include <filesystem>
#include <stdexcept>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <utility>

namespace GGPK {

Index::Index(const std::string& filePath, bool parsePaths, std::unique_ptr<IBundleFactory> factory,
             OpenMode mode) {
    if (!factory) {
        auto parentDir = PathToUtf8(Utf8Path(filePath).parent_path());
        factory = std::make_unique<DriveBundleFactory>(parentDir);
    }
    m_factory = std::move(factory);

    Host::LogInfo("[GGPK] Opening index: " + filePath
                  + (mode == OpenMode::ReadOnly ? " (read-only)" : ""));
    m_baseBundle = std::make_unique<Bundle>(filePath, nullptr, mode);
    if (mode == OpenMode::ReadOnly) {
        MarkReadOnly("opened read-only");
    } else if (m_baseBundle->IsReadOnly()) {
        MarkReadOnly("_.index.bin could only be opened read-only: " + m_baseBundle->GetReadOnlyReason());
        Host::LogWarn("[GGPK] Index opened read-only (" + m_readOnlyReason + "); writes are refused");
    }
    Load(parsePaths);
}

Index::Index(IIndexStorage& storage, bool parsePaths, std::unique_ptr<IBundleFactory> factory, OpenMode mode)
    : m_factory(std::move(factory))
    , m_storage(&storage) {
    if (mode == OpenMode::ReadOnly)
        MarkReadOnly("opened read-only");
    m_baseBundle = std::make_unique<Bundle>(storage.Read());
    Load(parsePaths);
}

Index::~Index() = default;

void Index::Load(bool parsePaths) {
    {
        const auto data = m_baseBundle->ReadAll();
        m_baseBundle->ReleaseStorage();   // Save writes a new one; nothing reads this one again
        Host::LogInfo("[GGPK] Index decompressed: " + std::to_string(data.size()) + " bytes");
        ParseIndexData(data);
    }
    Host::LogInfo("[GGPK] Parsed: " + std::to_string(m_bundles.size()) + " bundles, "
        + std::to_string(m_files.size()) + " files, "
        + std::to_string(m_directories.size()) + " directories"
        + ", hash mode: " + std::string(m_useMurmurHash ? "MurmurHash64A" : "FNV1a64"));

    if (parsePaths) {
        int failed = ParsePaths();
        if (failed != 0)
            Host::LogWarn("[GGPK] ParsePaths: " + std::to_string(failed) + " file(s) failed path resolution (orphaned hash entries, safe to ignore)");
    } else if (m_readOnly) {
        std::vector<uint8_t>().swap(m_directoryBundleData);   // 75 MB of the game's index
    }
}

void Index::ParseIndexData(const std::vector<uint8_t>& data) {
    const uint8_t* p = data.data();
    const uint8_t* const end = p + data.size();

    // Every count and length is untrusted: checked against the bytes that are left before it
    // sizes a buffer or moves the pointer.
    auto left = [&] { return static_cast<int64_t>(end - p); };
    auto readInt = [&]() -> int32_t {
        if (left() < static_cast<int64_t>(sizeof(int32_t))) throw std::runtime_error("Index data truncated");
        int32_t val;
        std::memcpy(&val, p, sizeof(int32_t));
        p += sizeof(int32_t);
        return val;
    };
    auto readCount = [&](int64_t bytesEach, const char* what) -> size_t {
        const int32_t count = readInt();
        if (count < 0 || count * bytesEach > left())
            throw std::runtime_error("Index data truncated (" + std::string(what) + ")");
        return static_cast<size_t>(count);
    };

    const size_t bundleCount = readCount(2 * sizeof(int32_t), "bundles");
    m_bundles.reserve(bundleCount);

    for (size_t i = 0; i < bundleCount; ++i) {
        const size_t pathLength = readCount(1, "bundle path");
        std::string path(reinterpret_cast<const char*>(p), pathLength);
        p += pathLength;
        int32_t uncompressedSize = readInt();

        m_bundles.push_back(std::make_unique<BundleRecord>(std::move(path), uncompressedSize, this, static_cast<int32_t>(i)));
        if (m_bundles.back()->IsCustom())
            m_customBundles.push_back(m_bundles.back().get());
    }

    const size_t fileCount = readCount(FileRecord::RECORD_LENGTH, "file records");
    m_files.reserve(fileCount);
    if (!m_readOnly)
        m_fileOrder.reserve(fileCount);

    size_t doubled = 0;
    for (size_t i = 0; i < fileCount; ++i) {
        uint64_t nameHash;
        std::memcpy(&nameHash, p, sizeof(uint64_t));
        p += sizeof(uint64_t);

        int32_t bundleIndex = readInt();
        int32_t offset = readInt();
        int32_t size = readInt();

        if (bundleIndex < 0 || bundleIndex >= static_cast<int32_t>(m_bundles.size()))
            throw std::runtime_error("Invalid bundle index in file record");

        auto* bundle = m_bundles[static_cast<size_t>(bundleIndex)].get();
        bundle->m_committedEnd = (std::max)(bundle->m_committedEnd, static_cast<int64_t>(offset) + size);
        const auto [it, added] = m_files.try_emplace(nameHash);
        if (!added) {
            ++doubled;
            continue;
        }
        it->second = std::make_unique<FileRecord>(nameHash, bundle, offset, size);
        bundle->AddFile(it->second.get());
        if (!m_readOnly)
            m_fileOrder.push_back(it->second.get());
    }
    if (doubled != 0)
        Host::LogWarn("[GGPK] " + std::to_string(doubled) + " file record(s) with a path hash already read were ignored (damaged index)");

    m_directories.resize(readCount(sizeof(IndexDirectoryRecord), "directories"));
    const size_t dirBytes = m_directories.size() * sizeof(IndexDirectoryRecord);
    if (dirBytes != 0)
        std::memcpy(m_directories.data(), p, dirBytes);
    p += dirBytes;

    // The rest is the directory bundle: the paths, compressed (ParsePaths).
    m_directoryBundleData.assign(p, end);

    // The first directory is the root: the hash of its empty path tells the algorithm.
    if (!m_directories.empty())
        m_useMurmurHash = (m_directories[0].pathHash == NameHash::MURMUR_EMPTY_HASH);
}

int Index::ParsePaths() {
    if (m_pathsParsed)
        return 0;

    if (m_readOnly && m_directoryBundleData.empty())
        throw std::runtime_error("The paths of this read-only index were not kept: open it with its paths");

    // Decompress the directory bundle data (it's a bundle within the index). Save writes the
    // stored bytes back, a read-only index needs them no more.
    std::vector<uint8_t> directory;
    {
        std::vector<uint8_t> stored;
        if (m_readOnly)
            stored.swap(m_directoryBundleData);
        else
            stored = m_directoryBundleData;
        directory = Bundle(std::move(stored)).ReadAll();
    }

    int failed = 0;
    int skippedDirs = 0;
    const uint8_t* base = directory.data();
    const uint8_t* dataEnd = base + directory.size();
    const int64_t dirDataSize = static_cast<int64_t>(directory.size());

    // Reused for every path (no allocation per path once warm): the directory record's
    // prefixes (the first tempCount entries), the path being built and its lowered copy.
    std::vector<std::string> temp;
    size_t tempCount = 0;
    std::string combined;
    std::string lower;

    for (const auto& d : m_directories) {
        // Untrusted: a corrupt offset or size must not become a pointer.
        if (d.offset < 0 || d.size < 4 ||
            static_cast<int64_t>(d.offset) + d.size > dirDataSize) {
            ++skippedDirs;
            continue;
        }

        tempCount = 0;   // each directory record starts with no prefixes
        bool baseMode = false;
        const uint8_t* offset = base + d.offset;
        const uint8_t* ptr = offset;
        const uint8_t* dirEnd = offset + d.size;

        while (ptr - offset <= d.size - 4) {
            if (ptr + 4 > dirEnd) break;

            int32_t index;
            std::memcpy(&index, ptr, sizeof(int32_t));
            ptr += sizeof(int32_t);

            if (index == 0) {
                baseMode = !baseMode;
                if (baseMode)
                    tempCount = 0;
            } else {
                index -= 1;

                const uint8_t* strStart = ptr;
                while (ptr < dataEnd && *ptr != 0)
                    ++ptr;
                size_t strLen = static_cast<size_t>(ptr - strStart);
                if (ptr < dataEnd) ++ptr;

                // Prefix + current string (no prefix when the index is out of range)
                const bool hasPrefix = index >= 0 && index < static_cast<int32_t>(tempCount);
                if (baseMode) {
                    if (tempCount == temp.size())
                        temp.emplace_back();
                    std::string& slot = temp[tempCount];
                    if (hasPrefix)
                        slot = temp[static_cast<size_t>(index)];   // another entry: index < tempCount
                    else
                        slot.clear();
                    slot.append(reinterpret_cast<const char*>(strStart), strLen);
                    ++tempCount;
                } else {
                    if (hasPrefix)
                        combined = temp[static_cast<size_t>(index)];
                    else
                        combined.clear();
                    combined.append(reinterpret_cast<const char*>(strStart), strLen);

                    uint64_t hash;
                    if (m_useMurmurHash) {
                        // The same rule as NameHash::ComputeHash.
                        lower.resize(combined.size());
                        for (size_t i = 0; i < combined.size(); ++i)
                            lower[i] = static_cast<char>(NameHash::AsciiLower(static_cast<uint8_t>(combined[i])));
                        hash = NameHash::MurmurHash64A(reinterpret_cast<const uint8_t*>(lower.data()), lower.size());
                    } else {
                        hash = NameHash::FNV1a64Hash(reinterpret_cast<const uint8_t*>(combined.data()), combined.size());
                    }

                    auto it = m_files.find(hash);
                    if (it != m_files.end()) {
                        it->second->SetPath(combined);
                    } else {
                        ++failed;
                    }
                }
            }
        }
    }

    if (skippedDirs != 0)
        Host::LogWarn("[GGPK] ParsePaths: skipped " + std::to_string(skippedDirs)
            + " directory record(s) with out-of-range offsets (corrupt index data)");

    m_pathsParsed = true;
    return failed;
}

std::unique_ptr<DirectoryNode> Index::BuildTree(bool ignoreNullPath) {
    if (!ignoreNullPath && !m_pathsParsed)
        throw std::runtime_error("ParsePaths() must be called before BuildTree()");

    auto root = std::make_unique<DirectoryNode>("");

    // Collect and sort files by path for deterministic tree building
    std::vector<FileRecord*> sortedFiles;
    sortedFiles.reserve(m_files.size());
    for (auto& [hash, fr] : m_files) {
        if (fr->GetPath().empty()) {
            if (!ignoreNullPath)
                throw std::runtime_error("File has empty path - Index may be broken");
            continue;
        }
        sortedFiles.push_back(fr.get());
    }
    std::sort(sortedFiles.begin(), sortedFiles.end(),
              [](const FileRecord* a, const FileRecord* b) { return a->GetPath() < b->GetPath(); });

    // The directories of the previous path, reused for the common leading segments (paths
    // are sorted, so neighbours share most of their directories), and the most recently
    // created child directory of each directory.
    struct Level {
        std::string_view name;
        DirectoryNode* node;
    };
    std::vector<Level> chain;
    std::vector<std::string_view> segments;
    std::unordered_map<const DirectoryNode*, DirectoryNode*> lastChildDir;

    for (auto* fr : sortedFiles) {
        const auto& path = fr->GetPath();

        // The directory segments up to the last '/', then the file name.
        segments.clear();
        size_t start = 0;
        size_t lastSlash = path.rfind('/');

        if (lastSlash != std::string::npos) {
            size_t pos = 0;
            while (pos < lastSlash) {
                size_t nextSlash = path.find('/', pos);
                if (nextSlash == std::string::npos || nextSlash > lastSlash)
                    nextSlash = lastSlash;
                segments.emplace_back(path.data() + pos, nextSlash - pos);
                pos = nextSlash + 1;
            }
            start = lastSlash + 1;
        }

        size_t depth = 0;
        while (depth < chain.size() && depth < segments.size() && chain[depth].name == segments[depth])
            ++depth;
        chain.resize(depth);
        DirectoryNode* parent = depth ? chain[depth - 1].node : root.get();
        for (size_t i = depth; i < segments.size(); ++i) {
            // Sorted paths keep each directory's files contiguous: the only existing child
            // directory this segment can name is the parent's most recently created one
            // (the chain leaves it only for files of the parent itself, e.g. "a//x"
            // between "a//b/c" and "a//d/e"). Gate: ggpk_bundle_test build_tree.
            DirectoryNode*& last = lastChildDir[parent];
            if (!last || last->GetName() != segments[i])
                last = parent->AddChildDir(std::string(segments[i]));
            parent = last;
            chain.push_back({segments[i], parent});
        }

        parent->AddChild(std::make_unique<FileNode>(path.substr(start), fr, parent));
    }

    return root;
}

FileRecord* Index::TryGetFile(const std::string& path) {
    uint64_t hash = ComputeNameHash(path);
    auto it = m_files.find(hash);
    return (it != m_files.end()) ? it->second.get() : nullptr;
}

uint64_t Index::ComputeNameHash(const std::string& path) const {
    return NameHash::ComputeHash(path, m_useMurmurHash);
}

namespace {

/// End of the last file of `bundle` as its records are now. int64: records come from disk, a
/// corrupt offset must not overflow into a small size.
int64_t EndOfFiles(const BundleRecord& bundle) {
    int64_t end = 0;
    for (const FileRecord* f : bundle.GetFiles())
        end = (std::max)(end, static_cast<int64_t>(f->GetOffset()) + f->GetSize());
    return end;
}

} // namespace

void Index::OpenBundleToWrite() {
    ThrowIfChangedOnDisk();

    for (auto* cb : m_customBundles) {
        // What the index on disk names stays where it is until a new index replaces it: an
        // Apply that stops half way leaves the installed game as it was.
        const int64_t used = (std::max)(EndOfFiles(*cb), cb->m_committedEnd);
        if (used >= maxBundleSize)
            continue;
        try {
            auto bundle = m_factory->GetBundle(cb);
            // Held by the running game, or without a file of its own (read from inside
            // Content.ggpk).
            if (bundle->IsReadOnly())
                continue;
            // The index can claim more than the file holds (a bundle of an older save): its
            // files written this session go to another bundle, which heals the index
            // (crash_506).
            if (used > bundle->GetUncompressedSize()) {
                Host::LogWarn("[GGPK] Custom bundle " + cb->GetPath() + " holds "
                    + std::to_string(bundle->GetUncompressedSize())
                    + " bytes but the index expects " + std::to_string(used)
                    + "; skipping it for writes (stale bundle from an interrupted save)");
                continue;
            }
            auto content = bundle->Read(0, static_cast<int32_t>(used));
            m_bundleToWrite = std::move(bundle);
            m_writeBuffer = std::move(content);
            return;
        } catch (const std::exception& ex) {
            Host::LogWarn("[GGPK] Custom bundle " + cb->GetPath() + " cannot be read; skipping it for writes: " + ex.what());
        }
    }

    // A new custom bundle under a name neither this index nor the one on disk uses.
    auto nameOf = [](size_t n) { return BundleRecord::kCustomPath + std::to_string(n); };
    auto taken = [&](size_t n) {
        const std::string name = nameOf(n);
        return std::any_of(m_customBundles.begin(), m_customBundles.end(), [&](const BundleRecord* b) { return b->GetPathBase() == name; })
            || std::find(m_deleteOnCommit.begin(), m_deleteOnCommit.end(), name + ".bundle.bin") != m_deleteOnCommit.end();
    };
    size_t n = m_customBundles.size();
    if (taken(n))
        for (n = 0; taken(n); ++n) {}

    auto record = std::make_unique<BundleRecord>(nameOf(n), 0, this, static_cast<int32_t>(m_bundles.size()));
    m_factory->CreateBundle(record->GetPath());
    auto bundle = m_factory->GetBundle(record.get());
    if (bundle->IsReadOnly())
        throw std::runtime_error("Cannot write " + record->GetPath() + " (" + bundle->GetReadOnlyReason() + ")");
    m_bundles.push_back(std::move(record));
    m_customBundles.push_back(m_bundles.back().get());
    m_bundleToWrite = std::move(bundle);
    m_writeBuffer.clear();
}

void Index::SaveBundleToWrite() {
    // Its file is replaced: nothing read from the old one may be served afterwards.
    m_readCache.InvalidateBundle(m_bundleToWrite->GetRecord());
    ++m_storageGeneration;
    m_bundleToWrite->Save(m_writeBuffer);
    m_bundleToWrite.reset();
    m_writeBuffer.clear();
}

void Index::ThrowIfChangedOnDisk() const {
    if (!(m_storage ? m_storage->IsCurrent() : m_baseBundle->IsCurrentOnDisk()))
        throw std::runtime_error("The game files were changed since they were opened (by the game's update, Smoother or "
                                 "GGPK Explorer). The change was not saved: load them again and repeat it.");
}

void Index::ThrowIfReadOnly() const {
    if (m_readOnly)
        throw std::runtime_error("Cannot write game files: the index is read-only (" + m_readOnlyReason
                                 + "). Close the game and try again.");
}

void Index::Save() {
    ThrowIfReadOnly();
    std::unique_lock<std::shared_mutex> storage(m_storageMutex);
    std::lock_guard<std::mutex> io(ioMutex);
    SaveLocked();
}

void Index::SaveLocked() {
    ThrowIfReadOnly();
    if (!m_unsaved) {
        Host::LogInfo("[GGPK] Nothing to save: no file was written since the index was read or saved");
        return;
    }
    ThrowIfChangedOnDisk();
    // Bundles are rewritten and BundleRecords may be erased below: nothing read before
    // may be served afterwards (and no cached handle is kept on a file being rewritten).
    m_readCache.Clear();
    ++m_storageGeneration;

    // 1. The pending custom bundle. It keeps every byte the index on disk names.
    if (m_bundleToWrite && !m_writeBuffer.empty())
        SaveBundleToWrite();
    m_bundleToWrite.reset();

    // 2. Drop the custom bundles without files. Their files stay until step 4: the index on
    //    disk names them.
    std::erase_if(m_customBundles, [this](BundleRecord* cb) {
        if (!cb->GetFiles().empty())
            return false;
        const auto it = std::find_if(m_bundles.begin(), m_bundles.end(), [cb](const auto& b) { return b.get() == cb; });
        m_deleteOnCommit.push_back(cb->GetPath());
        m_retiredBundles.push_back(std::move(*it));   // never freed while the Index lives
        m_bundles.erase(it);
        return true;
    });

    // 3. The index, in one step.
    m_baseBundle->Save(SerializeIndexData());
    if (m_storage)
        m_storage->Replace(m_baseBundle->TakeMemoryData());

    // 4. From here on the new index counts.
    m_unsaved = false;
    for (auto* cb : m_customBundles)
        cb->m_committedEnd = EndOfFiles(*cb);
    for (const std::string& path : std::exchange(m_deleteOnCommit, {}))
        m_factory->DeleteBundle(path);
}

std::vector<uint8_t> Index::SerializeIndexData() {
    int64_t total = 3 * sizeof(int32_t) + static_cast<int64_t>(m_fileOrder.size()) * FileRecord::RECORD_LENGTH
        + static_cast<int64_t>(m_directories.size() * sizeof(IndexDirectoryRecord) + m_directoryBundleData.size());
    for (const auto& b : m_bundles)
        total += static_cast<int64_t>(2 * sizeof(int32_t) + b->GetPathBase().size());
    if (total > INT32_MAX)
        throw std::runtime_error("The index is too large to save");

    std::vector<uint8_t> data(static_cast<size_t>(total));
    uint8_t* p = data.data();
    auto put = [&p](const void* from, size_t size) {
        if (size != 0)
            std::memcpy(p, from, size);
        p += size;
    };
    auto putInt = [&put](int32_t value) { put(&value, sizeof(value)); };

    putInt(static_cast<int32_t>(m_bundles.size()));
    for (size_t i = 0; i < m_bundles.size(); ++i) {
        BundleRecord& b = *m_bundles[i];
        b.m_bundleIndex = static_cast<int32_t>(i);   // dropping a bundle moves the ones behind it
        putInt(static_cast<int32_t>(b.GetPathBase().size()));
        put(b.GetPathBase().data(), b.GetPathBase().size());
        putInt(b.GetUncompressedSize());
    }

    putInt(static_cast<int32_t>(m_fileOrder.size()));
    for (const FileRecord* f : m_fileOrder) {
        const uint64_t hash = f->GetPathHash();
        put(&hash, sizeof(hash));
        putInt(f->GetBundleRecord()->GetBundleIndex());
        putInt(f->GetOffset());
        putInt(f->GetSize());
    }

    putInt(static_cast<int32_t>(m_directories.size()));
    put(m_directories.data(), m_directories.size() * sizeof(IndexDirectoryRecord));
    put(m_directoryBundleData.data(), m_directoryBundleData.size());
    return data;
}

// The FileRecord methods are here because they need Index and Bundle.
std::vector<uint8_t> FileRecord::Read(Bundle* bundle) const {
    if (bundle) {
        return bundle->Read(m_offset, m_size);
    }

    auto* index = GetBundleRecord()->GetIndex();
    std::shared_lock<std::shared_mutex> storage(index->m_storageMutex);
    BundleRecord* record;
    int32_t offset, size;
    {
        // Until the open custom bundle is saved, the bytes written into it exist only in the
        // write buffer: it comes before any cache or bundle on disk.
        std::lock_guard<std::mutex> io(index->ioMutex);
        record = GetBundleRecord();
        offset = m_offset;
        size = m_size;
        if (index->m_bundleToWrite &&
            record == index->m_bundleToWrite->GetRecord() &&
            !index->m_writeBuffer.empty()) {
            const int64_t endPos = static_cast<int64_t>(offset) + size;
            if (offset >= 0 && size >= 0 &&
                endPos <= static_cast<int64_t>(index->m_writeBuffer.size())) {
                return std::vector<uint8_t>(
                    index->m_writeBuffer.begin() + offset,
                    index->m_writeBuffer.begin() + endPos);
            }
        }
    }
    return index->ReadFromBundle(record, offset, size);
}

std::shared_ptr<Bundle> Index::AcquireReadBundle(BundleRecord* record) {
    std::shared_ptr<Bundle> bundle;
    // Custom bundles are the ones another Index or program rewrites (Smoother's Apply while
    // GGPK Explorer holds one, a second POEFixer): re-checked against their file per acquire.
    const bool mayChange = record->IsCustom();
    try {
        bundle = m_readCache.AcquireBundle(record, *m_factory, mayChange);
    } catch (const std::exception& ex) {   // its reason reaches the UI
        throw std::runtime_error("Failed to get bundle: " + record->GetPath()
                                 + " (" + std::string(ex.what()) + ")");
    }
    if (!bundle)
        throw std::runtime_error("Failed to get bundle: " + record->GetPath());
    return bundle;
}

std::shared_ptr<const DecodedChunk> Index::GetChunk(Bundle& bundle, const BundleRecord* record, int32_t chunk) {
    if (auto hit = m_readCache.FindChunk(record, chunk, bundle.GetChunkDecodedSize(chunk), bundle.GetIdentity())) {
        m_readCache.CountChunkHit();
        return hit;
    }
    auto decoded = std::make_shared<DecodedChunk>();
    decoded->size = bundle.GetChunkDecodedSize(chunk);
    decoded->source = bundle.GetIdentity();
    decoded->data.reset(new uint8_t[static_cast<size_t>(decoded->size)]);   // no zero-fill
    bundle.DecodeChunks(chunk, chunk + 1, decoded->data.get(), false);
    m_readCache.CountDecoded(1, static_cast<uint64_t>(decoded->size));
    m_readCache.PutChunk(record, chunk, decoded);
    return decoded;
}

std::vector<uint8_t> Index::ReadFromBundle(BundleRecord* record, int32_t offset, int32_t size) {
    auto bundle = AcquireReadBundle(record);
    if (size == 0)
        return {};
    if (offset < 0 || size < 0 ||
        static_cast<int64_t>(offset) + size > static_cast<int64_t>(bundle->GetUncompressedSize()))
        throw std::out_of_range("Read range out of bounds");

    const int64_t cs = bundle->GetChunkSize();
    const int64_t begin = offset;
    const int64_t end = begin + size;
    const int32_t c0 = static_cast<int32_t>(begin / cs);
    const int32_t c1 = static_cast<int32_t>((end - 1) / cs) + 1;
    auto chunkStart = [&](int32_t c) { return static_cast<int64_t>(c) * cs; };
    auto chunkEnd = [&](int32_t c) { return chunkStart(c) + bundle->GetChunkDecodedSize(c); };

    std::vector<uint8_t> result;
    if (c1 - c0 <= 2) {
        // Small file: one or two chunks, from the cache (decoded once, shared by the
        // neighbouring files of the same chunk). No zero-filled buffer, one copy.
        result.reserve(static_cast<size_t>(size));
        for (int32_t c = c0; c < c1; ++c) {
            auto chunk = GetChunk(*bundle, record, c);
            const int64_t from = (std::max)(begin, chunkStart(c)) - chunkStart(c);
            const int64_t to = (std::min)(end, chunkEnd(c)) - chunkStart(c);
            result.insert(result.end(), chunk->data.get() + from, chunk->data.get() + to);
        }
        return result;
    }

    // Large file: chunks wholly inside decode straight into the result (in parallel, not
    // cached: they belong to this file alone); the partial first/last chunk may hold
    // neighbouring files and goes through the cache.
    result.resize(static_cast<size_t>(size));
    const int32_t f0 = chunkStart(c0) == begin ? c0 : c0 + 1;
    const int32_t f1 = chunkEnd(c1 - 1) == end ? c1 : c1 - 1;
    if (c0 < f0) {
        auto chunk = GetChunk(*bundle, record, c0);
        std::memcpy(result.data(), chunk->data.get() + (begin - chunkStart(c0)),
                    static_cast<size_t>(chunkEnd(c0) - begin));
    }
    bundle->DecodeChunks(f0, f1, result.data() + (chunkStart(f0) - begin), true);
    m_readCache.CountDecoded(static_cast<uint64_t>(f1 - f0),
                             static_cast<uint64_t>((std::min)(chunkStart(f1), static_cast<int64_t>(bundle->GetUncompressedSize())) - chunkStart(f0)));
    if (f1 < c1) {
        auto chunk = GetChunk(*bundle, record, c1 - 1);
        std::memcpy(result.data() + (chunkStart(c1 - 1) - begin), chunk->data.get(),
                    static_cast<size_t>(end - chunkStart(c1 - 1)));
    }
    return result;
}

namespace {

struct BatchItem {
    size_t position;
    FileRecord* record;
    BundleRecord* bundle;     // where the snapshot found the file (dereferenced only while a
                              // file still names it, under the storage lock)
    int32_t bundleIndex;      // the snapshot's, so sorting never touches the record
    int32_t offset;
    int32_t size;
};

} // namespace

ReadFilesResult Index::ReadFiles(const std::vector<FileRecord*>& records, const ReadFilesSink& sink,
                                 const std::atomic<bool>* cancel, unsigned workers) {
    ReadFilesOptions options;
    options.workers = workers;
    return ReadFiles(records, sink, cancel, options);
}

ReadFilesResult Index::ReadFiles(const std::vector<FileRecord*>& records, const ReadFilesSink& sink,
                                 const std::atomic<bool>* cancel, const ReadFilesOptions& options) {
    if (!sink)
        throw std::invalid_argument("ReadFiles needs a sink");

    std::atomic<size_t> delivered{0}, failed{0};
    std::atomic<bool> stop{false};          // cancelled or a sink threw
    std::atomic<bool> cancelled{false};
    std::mutex sinkMutex, stateMutex;
    std::exception_ptr sinkFailure;
    std::vector<size_t> viaRead;            // positions read through FileRecord::Read

    auto isCancelled = [&]() {
        if (stop.load(std::memory_order_relaxed))
            return true;
        if (cancel && cancel->load(std::memory_order_relaxed)) {
            cancelled = true;
            stop = true;
            return true;
        }
        return false;
    };
    // Calls the sink; an exception from it stops the batch (rethrown at the end).
    auto deliver = [&](size_t position, FileRecord* record, std::vector<uint8_t>&& bytes, const std::string* error) {
        if (isCancelled())
            return;
        try {
            if (options.serializeSink) {
                std::lock_guard<std::mutex> lock(sinkMutex);
                sink(position, record, std::move(bytes), error);
            } else {
                sink(position, record, std::move(bytes), error);
            }
            ++(error ? failed : delivered);
        } catch (...) {
            std::lock_guard<std::mutex> lock(stateMutex);
            if (!sinkFailure)
                sinkFailure = std::current_exception();
            stop = true;
        }
    };

    // 1. Snapshot every record's location. Files in the pending write buffer are sent to the
    //    normal read path by the per-group check below, like files that move later.
    std::vector<BatchItem> items;
    std::vector<std::pair<size_t, std::string>> refused;
    items.reserve(records.size());
    {
        std::shared_lock<std::shared_mutex> storage(m_storageMutex);
        std::lock_guard<std::mutex> io(ioMutex);
        for (size_t i = 0; i < records.size(); ++i) {
            FileRecord* r = records[i];
            if (!r) {
                refused.emplace_back(i, "null file record");
                continue;
            }
            BundleRecord* br = r->GetBundleRecord();
            if (br->GetIndex() != this) {
                refused.emplace_back(i, "file record of another index");
                continue;
            }
            items.push_back({i, r, br, br->GetBundleIndex(), r->GetOffset(), r->GetSize()});
        }
    }

    // Sorted on the snapshot alone: a sink call below may already Write or Save.
    std::sort(items.begin(), items.end(), [](const BatchItem& a, const BatchItem& b) {
        if (a.bundleIndex != b.bundleIndex) return a.bundleIndex < b.bundleIndex;
        if (a.bundle != b.bundle) return a.bundle < b.bundle;
        if (a.offset != b.offset) return a.offset < b.offset;
        if (a.size != b.size) return a.size < b.size;
        return a.position < b.position;
    });
    std::vector<std::pair<size_t, size_t>> groups;   // [begin, end) per bundle
    for (size_t i = 0; i < items.size();) {
        size_t j = i + 1;
        while (j < items.size() && items[j].bundle == items[i].bundle) ++j;
        groups.emplace_back(i, j);
        i = j;
    }
    for (auto& [position, why] : refused)
        deliver(position, records[position], {}, &why);

    // 2. Workers take whole bundles. A sink call may Write or Save meanwhile: files move,
    //    bundle files are rewritten and Save may remove an emptied custom BundleRecord. So
    //    every file is checked against its snapshot under the storage lock before its
    //    bundle is opened and before its run is decoded (a file that moved takes the normal
    //    read path), and a group's BundleRecord is touched only under that lock while a file
    //    of the group still names it: Save removes a BundleRecord only once no file names it
    //    (and retires it rather than freeing it).
    static const std::string kOutOfRange = "Read range out of bounds";
    std::atomic<size_t> nextGroup{0};
    auto processGroup = [&](size_t g, std::vector<size_t>& moved) {
        const size_t first = groups[g].first, last = groups[g].second;
        BundleRecord* const br = items[first].bundle;
        std::shared_ptr<Bundle> bundle;
        uint64_t bundleGeneration = 0;
        int64_t cs = 1, total = 0;
        std::string groupError;
        // Caller holds m_storageMutex shared and ioMutex: the file is where the snapshot found
        // it and not in the pending write buffer.
        auto unchanged = [&](const BatchItem& it) {
            return it.record->GetBundleRecord() == it.bundle
                && it.record->GetOffset() == it.offset && it.record->GetSize() == it.size
                && !(m_bundleToWrite && it.bundle == m_bundleToWrite->GetRecord() && !m_writeBuffer.empty());
        };
        // Caller holds m_storageMutex shared and has seen a file of the group still in br.
        auto acquire = [&]() {
            bundle = AcquireReadBundle(br);
            bundleGeneration = m_storageGeneration;
            cs = bundle->GetChunkSize();
            total = bundle->GetUncompressedSize();
        };
        std::vector<char> gone(last - first, 0);   // moved before the bundle was opened
        {
            std::shared_lock<std::shared_mutex> storage(m_storageMutex);
            bool any = false;
            {
                std::lock_guard<std::mutex> io(ioMutex);
                for (size_t k = first; k < last; ++k) {
                    if (unchanged(items[k])) {
                        any = true;
                    } else {
                        gone[k - first] = 1;
                        moved.push_back(items[k].position);
                    }
                }
            }
            if (!any)
                return;   // every file left br (which Save may have removed): never opened
            try {
                acquire();
            } catch (const std::exception& ex) {
                groupError = ex.what();
            } catch (...) {
                groupError = "Failed to get bundle: " + br->GetPath();
            }
        }
        if (!groupError.empty()) {
            // The open failed while these files were still in br: FileRecord::Read fails alike.
            for (size_t k = first; k < last; ++k)
                if (!gone[k - first])
                    deliver(items[k].position, items[k].record, {}, &groupError);
            return;
        }
        auto chunkOf = [&](int64_t at) { return static_cast<int32_t>(at / cs); };

        size_t k = first;
        while (k < last) {
            if (isCancelled())
                return;
            // A run: neighbouring files whose chunks touch, within maxRunBytes decoded.
            size_t runEnd = k;
            int32_t r0 = 0, r1 = 0;
            std::vector<size_t> runErrors;   // out of range in the plan's geometry
            std::vector<size_t> runItems;
            bool haveData = false;           // runItems holds a non-empty file: [r0, r1) is set
            for (; runEnd < last; ++runEnd) {
                if (gone[runEnd - first])
                    continue;
                const BatchItem& it = items[runEnd];
                if (it.size == 0) {
                    // Empty once the bundle opens, whatever its offset: FileRecord::Read's
                    // outcome (ReadFromBundle returns before its range check).
                    runItems.push_back(runEnd);
                    continue;
                }
                const int64_t end = static_cast<int64_t>(it.offset) + it.size;
                if (it.offset < 0 || it.size < 0 || end > total) {
                    if (runItems.empty()) runErrors.push_back(runEnd);
                    else break;   // reported with the next run, in order
                    continue;
                }
                const int32_t c0 = chunkOf(it.offset), c1 = chunkOf(end - 1) + 1;
                if (!haveData) {
                    haveData = true;
                    r0 = c0;
                    r1 = c1;
                    runItems.push_back(runEnd);
                    if ((static_cast<int64_t>(r1) - r0) * cs > static_cast<int64_t>(options.maxRunBytes)) {
                        ++runEnd;   // a large file alone
                        break;
                    }
                    continue;
                }
                const int32_t n1 = (std::max)(r1, c1);
                if (c0 > r1 || (static_cast<int64_t>(n1) - r0) * cs > static_cast<int64_t>(options.maxRunBytes))
                    break;
                r1 = n1;
                runItems.push_back(runEnd);
            }
            if (runItems.empty() && runErrors.empty()) {
                k = runEnd;
                continue;
            }

            // Decode the run under the storage lock (every file re-checked against its
            // snapshot first), then hand the files out without any lock.
            std::vector<std::pair<size_t, std::vector<uint8_t>>> ready;
            std::vector<size_t> errors;   // runErrors still in br
            ready.reserve(runItems.size());
            {
                std::shared_lock<std::shared_mutex> storage(m_storageMutex);
                std::vector<size_t> still;
                {
                    std::lock_guard<std::mutex> io(ioMutex);
                    for (size_t x : runErrors) {
                        if (unchanged(items[x])) errors.push_back(x);
                        else moved.push_back(items[x].position);
                    }
                    for (size_t x : runItems) {
                        if (unchanged(items[x])) still.push_back(x);
                        else moved.push_back(items[x].position);
                    }
                }
                if ((!still.empty() || !errors.empty()) && bundleGeneration != m_storageGeneration) {
                    // Bundle files were saved since this bundle was opened (a file still names
                    // br): its header and table may be stale. Reopen; a changed geometry voids
                    // the run plan, and its files take the normal read path.
                    const int64_t oldCs = cs, oldTotal = total;
                    try {
                        acquire();
                    } catch (...) {
                        bundle.reset();
                    }
                    if (!bundle || cs != oldCs || total != oldTotal) {
                        for (size_t x : errors) moved.push_back(items[x].position);
                        for (size_t x : still) moved.push_back(items[x].position);
                        errors.clear();
                        still.clear();
                    }
                }
                try {
                    size_t dataItems = 0, lastData = 0;
                    for (size_t x : still)
                        if (items[x].size > 0) { ++dataItems; lastData = x; }
                    if (dataItems == 1 &&
                        (static_cast<int64_t>(r1) - r0) * cs > static_cast<int64_t>(options.maxRunBytes)) {
                        // One large file: straight into its own buffer (never a run buffer).
                        for (size_t x : still) {
                            if (x != lastData) { ready.emplace_back(x, std::vector<uint8_t>()); continue; }
                            const BatchItem& it = items[x];
                            std::vector<uint8_t> bytes(static_cast<size_t>(it.size));
                            bundle->ReadInto(it.offset, it.size, bytes.data(), false);
                            m_readCache.CountDecoded(static_cast<uint64_t>(r1 - r0), static_cast<uint64_t>(it.size));
                            ready.emplace_back(x, std::move(bytes));
                        }
                    } else {
                        const bool anyData = dataItems > 0;
                        std::unique_ptr<uint8_t[]> run;
                        int64_t runStart = static_cast<int64_t>(r0) * cs;
                        if (anyData) {
                            const int64_t runBytes = (std::min)(static_cast<int64_t>(r1) * cs, total) - runStart;
                            run.reset(new uint8_t[static_cast<size_t>(runBytes)]);   // no zero-fill
                            bundle->DecodeChunks(r0, r1, run.get(), false);
                            m_readCache.CountDecoded(static_cast<uint64_t>(r1 - r0), static_cast<uint64_t>(runBytes));
                        }
                        for (size_t x : still) {
                            const BatchItem& it = items[x];
                            if (it.size == 0) {
                                ready.emplace_back(x, std::vector<uint8_t>());
                                continue;
                            }
                            const uint8_t* from = run.get() + (it.offset - runStart);
                            ready.emplace_back(x, std::vector<uint8_t>(from, from + it.size));
                        }
                    }
                } catch (...) {
                    // A corrupt chunk fails the whole run: each of its files is read on its
                    // own instead (the normal path), so a file's outcome is exactly what
                    // FileRecord::Read gives it.
                    m_readCache.CountBatchRunFailure();
                    ready.clear();
                    for (size_t x : still)
                        moved.push_back(items[x].position);
                }
            }
            for (size_t x : errors)
                deliver(items[x].position, items[x].record, {}, &kOutOfRange);
            for (auto& [x, bytes] : ready) {
                if (isCancelled())
                    return;
                deliver(items[x].position, items[x].record, std::move(bytes), nullptr);
            }
            k = runEnd;
        }
    };

    auto worker = [&]() {
        std::vector<size_t> moved;
        try {
            for (;;) {
                if (isCancelled())
                    break;
                const size_t g = nextGroup.fetch_add(1);
                if (g >= groups.size())
                    break;
                processGroup(g, moved);
            }
        } catch (...) {
            // processGroup reports its own errors; this only keeps an unexpected one
            // (e.g. bad_alloc building a run) from escaping the thread.
            std::lock_guard<std::mutex> lock(stateMutex);
            if (!sinkFailure)
                sinkFailure = std::current_exception();
            stop = true;
        }
        std::lock_guard<std::mutex> lock(stateMutex);
        viaRead.insert(viaRead.end(), moved.begin(), moved.end());
    };

    unsigned threads = options.workers;
    if (threads == 0) {
        const unsigned hw = std::thread::hardware_concurrency();
        threads = (std::min)(hw == 0 ? 2u : hw, 4u);
    }
    threads = static_cast<unsigned>((std::min)(static_cast<size_t>(threads), (std::max)(groups.size(), static_cast<size_t>(1))));
    if (threads <= 1) {
        worker();
    } else {
        std::vector<std::thread> pool;
        pool.reserve(threads);
        try {
            for (unsigned t = 0; t < threads; ++t)
                pool.emplace_back(worker);
        } catch (...) {
            // Fewer threads than asked: the started ones, or this one when none started, do the work.
            if (pool.empty())
                worker();
        }
        for (auto& th : pool)
            th.join();
    }

    // 3. Files in the pending write buffer (or moved meanwhile): the normal read path.
    std::sort(viaRead.begin(), viaRead.end());
    for (size_t position : viaRead) {
        if (isCancelled())
            break;
        std::vector<uint8_t> bytes;
        std::string error;
        try {
            bytes = records[position]->Read();
        } catch (const std::exception& ex) {
            error = ex.what();
        } catch (...) {
            error = "unknown error";
        }
        deliver(position, records[position], std::move(bytes), error.empty() ? nullptr : &error);
    }

    if (sinkFailure)
        std::rethrow_exception(sinkFailure);
    if (cancel && cancel->load(std::memory_order_relaxed))
        cancelled = true;
    ReadFilesResult result;
    result.delivered = delivered.load();
    result.failed = failed.load();
    result.cancelled = cancelled.load();
    return result;
}

// ReadCache (ReadCache.h has no source file of its own).

namespace {

int64_t SteadyTicks() {
    return std::chrono::steady_clock::now().time_since_epoch().count();
}

} // namespace

std::shared_ptr<Bundle> ReadCache::AcquireBundle(BundleRecord* record, IBundleFactory& factory, bool validate) {
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        auto it = m_bundles.find(record);
        if (it != m_bundles.end()) {
            m_bundleOrder.splice(m_bundleOrder.begin(), m_bundleOrder, it->second);
            BundleEntry& entry = *it->second;
            bool current = true;
            if (entry.validate) {
                // Its file may have been rewritten by another Index or program since it was
                // opened (a stale header and table would decode the new bytes with the old
                // layout): checked on the handle, at most once per recheck interval.
                const int64_t now = SteadyTicks();
                if (now - entry.checkedAt >= m_recheckTicks) {
                    current = entry.bundle->IsUnchangedOnDisk();
                    entry.checkedAt = now;
                }
            }
            if (current) {
                m_bundleHits.fetch_add(1, std::memory_order_relaxed);
                return entry.bundle;
            }
            m_staleBundles.fetch_add(1, std::memory_order_relaxed);
            DropLocked(record);   // and reopened below
        }
    }
    // Open outside the lock (I/O); another thread may open the same bundle meanwhile.
    std::shared_ptr<Bundle> opened(factory.OpenForRead(record).release());
    if (!opened)
        return nullptr;
    m_bundleOpens.fetch_add(1, std::memory_order_relaxed);
    std::lock_guard<std::mutex> lock(m_mutex);
    // Every bundle open updates the record's size from the fresh header (Save writes it).
    record->SetUncompressedSize(opened->GetUncompressedSize());
    if (m_maxBundles == 0)
        return opened;   // not kept: every acquire opens the file again
    auto it = m_bundles.find(record);
    if (it != m_bundles.end()) {
        m_bundleOrder.splice(m_bundleOrder.begin(), m_bundleOrder, it->second);
        return it->second->bundle;
    }
    m_bundleOrder.push_front(BundleEntry{record, opened, validate, SteadyTicks()});
    m_bundles[record] = m_bundleOrder.begin();
    TrimLocked();
    return opened;
}

std::shared_ptr<const DecodedChunk> ReadCache::FindChunk(const BundleRecord* record, int32_t chunk, int32_t decodedSize,
                                                         const FileIdentity& source) {
    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = m_chunks.find(ChunkKey{record, chunk});
    if (it == m_chunks.end())
        return nullptr;
    if (it->second->second->size != decodedSize || !(it->second->second->source == source)) {
        // Decoded from another version of the bundle's file (a reader that still held the
        // replaced one may put its chunk after the new one was opened): never served.
        m_chunkBytes -= static_cast<size_t>(it->second->second->size);
        m_chunkOrder.erase(it->second);
        m_chunks.erase(it);
        return nullptr;
    }
    m_chunkOrder.splice(m_chunkOrder.begin(), m_chunkOrder, it->second);
    return it->second->second;
}

void ReadCache::PutChunk(const BundleRecord* record, int32_t chunk, std::shared_ptr<const DecodedChunk> data) {
    if (!data)
        return;
    std::lock_guard<std::mutex> lock(m_mutex);
    if (static_cast<size_t>(data->size) > m_chunkBudget)
        return;
    const ChunkKey key{record, chunk};
    if (m_chunks.count(key))
        return;
    m_chunkBytes += static_cast<size_t>(data->size);
    m_chunkOrder.emplace_front(key, std::move(data));
    m_chunks[key] = m_chunkOrder.begin();
    TrimLocked();
}

void ReadCache::TrimLocked() {
    while (m_bundleOrder.size() > m_maxBundles) {
        m_bundles.erase(m_bundleOrder.back().record);
        m_bundleOrder.pop_back();
    }
    while (m_chunkBytes > m_chunkBudget && !m_chunkOrder.empty()) {
        m_chunkBytes -= static_cast<size_t>(m_chunkOrder.back().second->size);
        m_chunks.erase(m_chunkOrder.back().first);
        m_chunkOrder.pop_back();
    }
}

void ReadCache::InvalidateBundle(const BundleRecord* record) {
    std::lock_guard<std::mutex> lock(m_mutex);
    DropLocked(record);
}

void ReadCache::DropLocked(const BundleRecord* record) {
    auto it = m_bundles.find(record);
    if (it != m_bundles.end()) {
        m_bundleOrder.erase(it->second);
        m_bundles.erase(it);
    }
    for (auto c = m_chunkOrder.begin(); c != m_chunkOrder.end();) {
        if (c->first.record == record) {
            m_chunkBytes -= static_cast<size_t>(c->second->size);
            m_chunks.erase(c->first);
            c = m_chunkOrder.erase(c);
        } else {
            ++c;
        }
    }
}

void ReadCache::Clear() {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_bundles.clear();
    m_bundleOrder.clear();
    m_chunks.clear();
    m_chunkOrder.clear();
    m_chunkBytes = 0;
}

void ReadCache::SetRecheckInterval(std::chrono::nanoseconds interval) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_recheckTicks = (std::max)(int64_t{0},
        static_cast<int64_t>(std::chrono::duration_cast<std::chrono::steady_clock::duration>(interval).count()));
}

void ReadCache::SetLimits(size_t maxBundles, size_t chunkBudgetBytes) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_maxBundles = maxBundles;
    m_chunkBudget = chunkBudgetBytes;
    TrimLocked();
}

ReadCacheStats ReadCache::Stats() const {
    ReadCacheStats s;
    s.bundleOpens = m_bundleOpens.load(std::memory_order_relaxed);
    s.bundleHits = m_bundleHits.load(std::memory_order_relaxed);
    s.chunksDecoded = m_chunksDecoded.load(std::memory_order_relaxed);
    s.chunkHits = m_chunkHits.load(std::memory_order_relaxed);
    s.bytesDecoded = m_bytesDecoded.load(std::memory_order_relaxed);
    s.staleBundles = m_staleBundles.load(std::memory_order_relaxed);
    s.batchRunFailures = m_batchRunFailures.load(std::memory_order_relaxed);
    std::lock_guard<std::mutex> lock(m_mutex);
    s.openBundles = m_bundleOrder.size();
    s.cachedChunks = m_chunkOrder.size();
    s.cachedChunkBytes = m_chunkBytes;
    return s;
}

void FileRecord::Write(const std::vector<uint8_t>& newContent, bool saveIndex) {
    Write(newContent.data(), static_cast<int32_t>(newContent.size()), saveIndex);
}

void FileRecord::Write(const uint8_t* data, int32_t size, bool saveIndex) {
    auto* index = GetBundleRecord()->GetIndex();
    index->ThrowIfReadOnly();
    // Readers wait while a write moves records and (at a rollover) rewrites a bundle.
    std::unique_lock<std::shared_mutex> storage(index->m_storageMutex);
    std::lock_guard<std::mutex> lock(index->ioMutex);

    if (!index->m_bundleToWrite)
        index->OpenBundleToWrite();

    auto& buffer = index->m_writeBuffer;
    const size_t at = buffer.size();
    if (size < 0 || at + static_cast<size_t>(size) > INT32_MAX)
        throw std::runtime_error("The file is too large for a bundle");
    BundleRecord* const oldBundle = GetBundleRecord();
    const int32_t oldOffset = m_offset, oldSize = m_size;
    buffer.insert(buffer.end(), data, data + size);
    Redirect(index->m_bundleToWrite->GetRecord(), static_cast<int32_t>(at), size);

    if (static_cast<int32_t>(buffer.size()) >= index->maxBundleSize) {
        try {
            // The bundle keeps the bytes the index on disk names, so that index stays valid.
            index->ThrowIfChangedOnDisk();
            index->SaveBundleToWrite();
        } catch (...) {
            Redirect(oldBundle, oldOffset, oldSize);
            buffer.resize(at);
            throw;
        }
    }

    if (saveIndex)
        index->SaveLocked();
}

void FileRecord::Redirect(BundleRecord* bundle, int32_t offset, int32_t size) {
    BundleRecord* current = GetBundleRecord();
    if (current != bundle) {
        if (bundle->GetIndex() != current->GetIndex())
            throw std::runtime_error("Cannot redirect file to bundle from different index");
        current->RemoveFile(this);
        m_bundleRecord.store(bundle, std::memory_order_relaxed);
        bundle->AddFile(this);
    }
    m_offset = offset;
    m_size = size;
    bundle->GetIndex()->m_unsaved = true;
}

} // namespace GGPK
