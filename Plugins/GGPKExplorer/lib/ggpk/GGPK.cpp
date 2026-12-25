#include "GGPK.h"
#include "Bundle.h" // BundleHeader, BundleBytesSize
#include "GGPKHost.h"
#include <algorithm>
#include <chrono>
#include <cstring>
#include <optional>
#include <stdexcept>
#include <Windows.h>
#include <bcrypt.h>
#pragma comment(lib, "bcrypt.lib")

namespace GGPK {

GGPKFile::GGPKFile(const std::string& filePath, OpenMode mode)
    : m_filePath(filePath) {
    if (mode == OpenMode::ReadWrite) {
        // When write access is refused (the running game) Content.ggpk is still readable: open
        // it read-only and let the write methods report why.
        try {
            (void)WritableFile::OpenExisting(filePath, "the read-write open was refused");
        } catch (const std::exception& ex) {
            m_readOnly = true;
            m_readOnlyReason = ex.what();
        }
    } else {
        m_readOnly = true;
        m_readOnlyReason = "opened read-only";
    }
    // Every read goes through this handle (positional, shared read/write/delete).
    m_readFile = ReadOnlyFile::Open(filePath, "Failed to open GGPK file");
    m_scratch.resize(4096);

    // GGPKRecord at offset 0: int32 length, tag, uint32 version, int64 rootDirOffset,
    // int64 firstFreeOffset
    LoadRecord(0, 28);
    int32_t tag = 0;
    if (m_scratchValid >= 8)
        std::memcpy(&tag, m_scratch.data() + 4, sizeof(int32_t));
    if (tag != RecordTag::GGPK || m_scratchValid < 28)
        throw std::runtime_error("Invalid GGPK file: first record is not GGPKRecord");

    int32_t versionInt;
    std::memcpy(&versionInt, m_scratch.data() + 8, sizeof(int32_t));
    m_version = static_cast<uint32_t>(versionInt);
    std::memcpy(&m_rootOffset, m_scratch.data() + 12, sizeof(int64_t));

    m_root = std::make_unique<GGPKTreeNode>();
    ReadDirectoryRecord(m_rootOffset, *m_root);
    ReadTree(*m_root);
    m_scratch.clear();
    m_scratch.shrink_to_fit();
    m_scratchValid = 0;
}

void GGPKFile::ThrowIfReadOnly(const char* operation) const {
    if (m_readOnly)
        throw std::runtime_error(std::string(operation) + ": " + m_filePath + " is open read-only ("
                                 + m_readOnlyReason + "). Close the game and try again.");
}

void GGPKFile::LoadRecord(int64_t offset, size_t needAtLeast) {
    // One positional read covers the header, the name and (for small directories) the
    // entries; EnsureRecordBytes reads the rest of a long record.
    const size_t want = (std::max)(needAtLeast, static_cast<size_t>(4096));
    if (m_scratch.size() < want)
        m_scratch.resize(want);
    m_scratchValid = 0;
    if (offset >= 0) {
        try {
            m_scratchValid = m_readFile.ReadAt(offset, m_scratch.data(), want);
        } catch (const std::exception&) {
            m_scratchValid = 0;
        }
    }
}

void GGPKFile::EnsureRecordBytes(int64_t offset, size_t size) {
    if (size <= m_scratchValid)
        return;
    if (size > (1u << 30))
        throw std::runtime_error("Corrupt GGPK record at offset " + std::to_string(offset));
    if (m_scratch.size() < size)
        m_scratch.resize(size);
    m_scratchValid += m_readFile.ReadAt(offset + static_cast<int64_t>(m_scratchValid),
                                        m_scratch.data() + m_scratchValid, size - m_scratchValid);
    if (m_scratchValid < size)
        throw std::runtime_error("Truncated GGPK record at offset " + std::to_string(offset));
}

GGPKRecordInfo GGPKFile::ReadRecordInfo(int64_t offset) {
    // A record past the end reads as length 0 / tag 0 (skipped by the walk).
    GGPKRecordInfo info{};
    info.offset = offset;
    LoadRecord(offset, 8);
    if (m_scratchValid >= 8) {
        std::memcpy(&info.length, m_scratch.data(), sizeof(int32_t));
        std::memcpy(&info.tag, m_scratch.data() + 4, sizeof(int32_t));
    }
    return info;
}

namespace {
std::string DecodeName(const uint8_t* p, int32_t chars, uint32_t version) {
    // Names are taken as ASCII (UTF-32 on version 4, else UTF-16LE).
    std::string name(static_cast<size_t>(chars), '\0');
    for (int32_t i = 0; i < chars; ++i) {
        if (version == 4) {
            uint32_t c;
            std::memcpy(&c, p + static_cast<size_t>(i) * 4, 4);
            name[static_cast<size_t>(i)] = static_cast<char>(c);
        } else {
            uint16_t c;
            std::memcpy(&c, p + static_cast<size_t>(i) * 2, 2);
            name[static_cast<size_t>(i)] = static_cast<char>(c);
        }
    }
    return name;
}
} // namespace

void GGPKFile::ReadDirectoryRecord(int64_t offset, GGPKTreeNode& node) {
    LoadRecord(offset, 48);
    ParseDirectoryRecord(offset, node);
}

void GGPKFile::ParseDirectoryRecord(int64_t offset, GGPKTreeNode& node) {
    // int32 length, tag, nameLength (incl. null), entryCount, SHA-256[32], name, entries
    int32_t length = 0, tag = 0, nameLength = 0, entryCount = 0;
    if (m_scratchValid >= 16) {
        std::memcpy(&length, m_scratch.data(), 4);
        std::memcpy(&tag, m_scratch.data() + 4, 4);
        std::memcpy(&nameLength, m_scratch.data() + 8, 4);
        std::memcpy(&entryCount, m_scratch.data() + 12, 4);
    }
    if (tag != RecordTag::PDIR)
        throw std::runtime_error("Expected PDIR record at offset " + std::to_string(offset));
    if (nameLength < 1 || entryCount < 0)
        throw std::runtime_error("Corrupt GGPK directory record at offset " + std::to_string(offset));

    node.offset = offset;
    node.length = length;
    node.isDirectory = true;

    const int64_t charSize = (m_version == 4) ? 4 : 2;
    const int64_t nameBytes = static_cast<int64_t>(nameLength) * charSize;
    const int64_t total = 48 + nameBytes + static_cast<int64_t>(entryCount) * 12;
    EnsureRecordBytes(offset, static_cast<size_t>(total));

    std::memcpy(node.hash.data(), m_scratch.data() + 16, 32);
    node.name = DecodeName(m_scratch.data() + 48, nameLength - 1, m_version);

    node.entriesOffset = offset + 48 + nameBytes;
    const uint8_t* entries = m_scratch.data() + 48 + nameBytes;
    node.entries.resize(static_cast<size_t>(entryCount));
    for (int32_t i = 0; i < entryCount; ++i) {
        std::memcpy(&node.entries[static_cast<size_t>(i)].nameHash, entries + static_cast<size_t>(i) * 12, sizeof(uint32_t));
        std::memcpy(&node.entries[static_cast<size_t>(i)].offset, entries + static_cast<size_t>(i) * 12 + 4, sizeof(int64_t));
    }
}

void GGPKFile::ParseFileRecord(int64_t offset, GGPKTreeNode& node) {
    // int32 length, tag, nameLength (incl. null), SHA-256[32], name, data
    int32_t length = 0, tag = 0, nameLength = 0;
    if (m_scratchValid >= 12) {
        std::memcpy(&length, m_scratch.data(), 4);
        std::memcpy(&tag, m_scratch.data() + 4, 4);
        std::memcpy(&nameLength, m_scratch.data() + 8, 4);
    }
    if (tag != RecordTag::FILE)
        throw std::runtime_error("Expected FILE record at offset " + std::to_string(offset));
    if (nameLength < 1)
        throw std::runtime_error("Corrupt GGPK file record at offset " + std::to_string(offset));

    node.offset = offset;
    node.length = length;
    node.isDirectory = false;

    const int64_t charSize = (m_version == 4) ? 4 : 2;
    const int64_t headerBytes = 44 + static_cast<int64_t>(nameLength) * charSize;
    EnsureRecordBytes(offset, static_cast<size_t>(headerBytes));

    std::memcpy(node.hash.data(), m_scratch.data() + 12, 32);
    node.name = DecodeName(m_scratch.data() + 44, nameLength - 1, m_version);

    node.dataOffset = offset + headerBytes;
    node.dataLength = length - static_cast<int32_t>(headerBytes);
}

void GGPKFile::ReadTree(GGPKTreeNode& dirNode, int depth) {
    // The real archive is five folders deep; a damaged one may name a folder inside itself.
    if (depth > 64)
        throw std::runtime_error("Corrupt GGPK directory record at offset " + std::to_string(dirNode.offset));
    for (auto& entry : dirNode.entries) {
        auto info = ReadRecordInfo(entry.offset);   // one read: the record is now in m_scratch

        if (info.tag == RecordTag::PDIR) {
            auto child = std::make_unique<GGPKTreeNode>();
            ParseDirectoryRecord(entry.offset, *child);
            child->parent = &dirNode;
            ReadTree(*child, depth + 1);
            dirNode.children[child->name] = std::move(child);
        } else if (info.tag == RecordTag::FILE) {
            auto child = std::make_unique<GGPKTreeNode>();
            ParseFileRecord(entry.offset, *child);
            child->parent = &dirNode;
            dirNode.children[child->name] = std::move(child);
        }
        // FREE and unreadable records are skipped.
    }
}

std::vector<uint8_t> GGPKFile::ReadAt(int64_t offset, int32_t size) const {
    if (size <= 0) return {};

    std::vector<uint8_t> buf(static_cast<size_t>(size));
    try {
        buf.resize(m_readFile.ReadAt(offset, buf.data(), buf.size()));
    } catch (const std::exception&) {
        return {};
    }
    return buf;
}

void GGPKFile::ReadExact(int64_t offset, void* buffer, size_t size, const std::string& what) const {
    m_readFile.ReadExact(offset, buffer, size, what);
}

std::vector<uint8_t> GGPKFile::ReadFileContent(const GGPKTreeNode* node) const {
    if (!node || node->isDirectory || node->dataLength <= 0)
        return {};

    return ReadAt(node->dataOffset, node->dataLength);
}

std::vector<uint8_t> GGPKFile::ReadBundleBytes(const GGPKTreeNode* node) const {
    if (!node || node->isDirectory)
        throw std::runtime_error("Cannot read a bundle from a non-file node");
    uint8_t head[sizeof(BundleHeader)];
    if (node->dataLength < static_cast<int32_t>(sizeof(head)))
        throw std::runtime_error("Truncated bundle in Content.ggpk: " + node->name);
    const std::string what = "Failed to read " + node->name + " from Content.ggpk";
    ReadExact(node->dataOffset, head, sizeof(head), what);
    std::vector<uint8_t> bytes(BundleBytesSize(head, static_cast<size_t>(node->dataLength)));
    ReadExact(node->dataOffset, bytes.data(), bytes.size(), what);
    return bytes;
}

namespace {

constexpr int64_t kRootField = 12;          // GGPK record: int64 offset of the root directory
constexpr int64_t kFirstFreeField = 20;     // GGPK record: int64 offset of the first FREE record

// The head of a FREE record; its next record's offset lies at kNextFree. Its length is
// unsigned: the game's own archives chain records of more than 2 GiB.
#pragma pack(push, 4)
struct FreeHead {
    uint32_t length;
    int32_t tag;
    int64_t next;
};
#pragma pack(pop)
constexpr int64_t kFreeHeadBytes = 16;
static_assert(sizeof(FreeHead) == kFreeHeadBytes);
constexpr int64_t kNextFree = 8;

constexpr const char* kChanged = "Content.ggpk was changed by another program since it was opened. Nothing was written.";

/// Position of the 8-byte offset in `parent`'s entry for the record at `childOffset`; -1 when
/// it has none.
int64_t EntryPosition(const GGPKTreeNode& parent, int64_t childOffset) {
    for (size_t i = 0; i < parent.entries.size(); ++i)
        if (parent.entries[i].offset == childOffset)
            return parent.entriesOffset + static_cast<int64_t>(i) * 12 + static_cast<int64_t>(sizeof(uint32_t));
    return -1;
}

/// A FREE record can give up `length` bytes when it is exactly as long or a FREE record remains.
bool CanHold(int64_t freeLength, int64_t length) {
    return freeLength == length || freeLength >= length + kFreeHeadBytes;
}

void WriteFreeLength(WritableFile& file, int64_t offset, int64_t length) {
    const auto field = static_cast<uint32_t>(length);
    file.WriteAt(offset, &field, sizeof(field));
}

} // namespace

bool GGPKFile::IsNodeCurrent(const GGPKTreeNode* node) const {
    if (!ReadOnlyFile::Open(m_filePath, "Failed to open GGPK file").Identity().SameFile(m_readFile.Identity()))
        return false;
    try {
        int64_t offset = 0;
        ReadExact(kRootField, &offset, sizeof(offset));
        if (offset != m_rootOffset)
            return false;
        for (; node; node = node->parent) {
            int32_t head[2]{};   // length, tag
            ReadExact(node->offset, head, sizeof(head));
            if (head[0] != node->length || head[1] != (node->isDirectory ? RecordTag::PDIR : RecordTag::FILE))
                return false;
            if (!node->parent)
                return node == m_root.get();
            const int64_t entry = EntryPosition(*node->parent, node->offset);
            if (entry < 0)
                return false;
            ReadExact(entry, &offset, sizeof(offset));
            if (offset != node->offset)
                return false;
        }
    } catch (const std::exception&) {
        // a record or entry past the end of the file: not what was read
    }
    return false;
}

WritableFile GGPKFile::OpenForWriting() const {
    WritableFile file = WritableFile::OpenExisting(m_filePath, "Failed to open GGPK file for writing");
    if (!file.Identity().SameFile(m_readFile.Identity()))
        throw std::runtime_error(kChanged);
    if (!file.TryLockAgainstOtherWriters())
        throw std::runtime_error("Content.ggpk is being written right now (Smoother or GGPK Explorer). Nothing was "
                                 "written: wait until that is done and try again.");
    return file;
}

std::vector<GGPKFile::FreeRecord> GGPKFile::WalkFreeRecords(int64_t length, int64_t fileSize) const {
    // The game's own archive chains about 7,000 records all over the file (seconds of seeking
    // on a hard disk). What this library freed is at the head: the first few are always read,
    // so that neighbours are found and joined.
    constexpr size_t kAlways = 32;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
    std::vector<FreeRecord> chain;
    std::unordered_set<int64_t> seen;
    bool found = false;
    try {
        FreeRecord record;
        record.link = kFirstFreeField;
        ReadExact(record.link, &record.offset, sizeof(record.offset));
        while (record.offset != 0 && (!found || chain.size() < kAlways) && std::chrono::steady_clock::now() < deadline) {
            FreeHead head{};
            ReadExact(record.offset, &head, sizeof(head));
            record.length = head.length;
            record.next = head.next;
            if (head.tag != RecordTag::FREE || record.length < kFreeHeadBytes
                || record.offset + record.length > fileSize || !seen.insert(record.offset).second)
                throw std::runtime_error("bad FREE record at offset " + std::to_string(record.offset));
            chain.push_back(record);
            found |= CanHold(record.length, length);
            record.link = record.offset + kNextFree;
            record.offset = record.next;
        }
    } catch (const std::exception& ex) {
        // The records before the damage are sound; the rest of the chain is left as it is.
        Host::LogWarn("[GGPK] The free space of Content.ggpk is only partly known: " + std::string(ex.what()));
    }
    return chain;
}

void GGPKFile::PushFree(WritableFile& file, std::vector<FreeRecord>& chain, int64_t offset, int64_t length) const {
    FreeHead head{static_cast<uint32_t>(length), RecordTag::FREE, 0};
    ReadExact(kFirstFreeField, &head.next, sizeof(head.next));
    file.WriteAt(offset, &head, sizeof(head));
    file.Flush();
    file.WriteAt(kFirstFreeField, &offset, sizeof(offset));
    if (!chain.empty())
        chain.front().link = offset + kNextFree;
    chain.insert(chain.begin(), FreeRecord{offset, head.next, kFirstFreeField, length});
}

void GGPKFile::UnlinkFree(WritableFile& file, std::vector<FreeRecord>& chain, size_t i) {
    file.WriteAt(chain[i].link, &chain[i].next, sizeof(chain[i].next));
    file.Flush();
    if (i > 0)
        chain[i - 1].next = chain[i].next;
    if (i + 1 < chain.size())
        chain[i + 1].link = chain[i].link;
    chain.erase(chain.begin() + static_cast<std::ptrdiff_t>(i));
}

void GGPKFile::FreeSpace(WritableFile& file, std::vector<FreeRecord>& chain, int64_t offset, int64_t length) const {
    // Joined with its neighbours: a record and what was left over beside it are one piece
    // again, large enough for the next version.
    auto fits = [&](const FreeRecord& r) { return r.length + length <= UINT32_MAX; };
    const auto behind = std::find_if(chain.begin(), chain.end(), [&](const FreeRecord& r) { return r.offset == offset + length && fits(r); });
    if (behind != chain.end()) {
        const int64_t more = behind->length;
        UnlinkFree(file, chain, static_cast<size_t>(behind - chain.begin()));
        length += more;
    }
    const auto before = std::find_if(chain.begin(), chain.end(), [&](const FreeRecord& r) { return r.offset + r.length == offset && fits(r); });
    if (before != chain.end()) {
        before->length += length;
        WriteFreeLength(file, before->offset, before->length);
    } else {
        PushFree(file, chain, offset, length);
    }
}

void GGPKFile::ReplaceFileContent(GGPKTreeNode* node, const uint8_t* data, int32_t size,
                                   GGPKTreeNode* parentDir, RecordHashMode hashMode) {
    if (!node || node->isDirectory)
        throw std::runtime_error("Cannot write to a non-file node");
    ThrowIfReadOnly("GGPK write");

    std::lock_guard<std::mutex> lock(m_writeMutex);

    GGPKTreeNode* parent = parentDir ? parentDir : node->parent;
    const int64_t entryAt = parent ? EntryPosition(*parent, node->offset) : -1;
    if (entryAt < 0)
        throw std::runtime_error("Content.ggpk has no directory entry for " + node->name);

    // The head of the new record. Smoother keeps the stored baseline digest; ordinary edits
    // hash the payload.
    std::array<uint8_t, 32> hash = node->hash;
    if (hashMode == RecordHashMode::Recompute && !ComputeSHA256(data, static_cast<size_t>(size), hash.data()))
        throw std::runtime_error("Failed to compute the SHA-256 digest of " + node->name);
    const size_t charSize = (m_version == 4) ? sizeof(uint32_t) : sizeof(uint16_t);   // UTF-32 (v4) or UTF-16LE
    const int32_t nameChars = static_cast<int32_t>(node->name.size()) + 1;            // with the terminator
    std::vector<uint8_t> head(44 + static_cast<size_t>(nameChars) * charSize);
    const int64_t recordBytes = static_cast<int64_t>(head.size()) + size;
    if (size < 0 || recordBytes > INT32_MAX)
        throw std::runtime_error("Too large for a GGPK record: " + node->name);
    const int32_t length = static_cast<int32_t>(recordBytes);
    std::memcpy(head.data(), &length, 4);
    std::memcpy(head.data() + 4, &RecordTag::FILE, 4);
    std::memcpy(head.data() + 8, &nameChars, 4);
    std::memcpy(head.data() + 12, hash.data(), hash.size());
    for (size_t i = 0; i < node->name.size(); ++i)
        head[44 + i * charSize] = static_cast<uint8_t>(node->name[i]);

    WritableFile file = OpenForWriting();
    if (!IsNodeCurrent(node))
        throw std::runtime_error(kChanged);

    Host::SetCrashStep("ggpk:save_write");
    const int64_t fileSize = file.Size();
    std::vector<FreeRecord> chain = WalkFreeRecords(length, fileSize);
    // The smallest FREE record that can hold it.
    size_t at = chain.size();
    for (size_t i = 0; i < chain.size(); ++i)
        if (CanHold(chain[i].length, length) && (at == chain.size() || chain[i].length < chain[at].length))
            at = i;
    const bool grow = at == chain.size();
    FreeRecord space;
    int64_t rest = 0, newOffset = 0, firstFree = 0;
    ReadExact(kFirstFreeField, &firstFree, sizeof(firstFree));
    try {
        // 1. Room for it. A file that grows gets a little more than the record needs: that
        //    part stays beside it as a FREE record, so a later, slightly larger version finds
        //    room in the same place instead of growing the archive by a whole copy again.
        if (grow) {
            const int64_t slot = length + (std::max)(static_cast<int64_t>(length / 16), kFreeHeadBytes);
            file.Resize(fileSize + slot);
            PushFree(file, chain, fileSize, slot);
            at = 0;
        }
        space = chain[at];
        rest = space.length - length;
        newOffset = space.offset + rest;   // its end: the head of the FREE record stays valid
        if (rest == 0)
            UnlinkFree(file, chain, at);   // nothing may follow the chain into the new record
        // 2. The new record, on the disk before anything names it.
        file.WriteAt(newOffset, head.data(), head.size());
        file.WriteAt(newOffset + static_cast<int64_t>(head.size()), data, static_cast<size_t>(size));
        file.Flush();
        if (rest != 0) {
            WriteFreeLength(file, space.offset, rest);
            file.Flush();
            chain[at].length = rest;
        }
        // 3. The switch.
        Host::SetCrashStep("ggpk:save_replace");
        file.WriteAt(entryAt, &newOffset, sizeof(newOffset));
    } catch (...) {
        // Give the room back (best effort) while the directory names the old record.
        try {
            int64_t named = 0;
            ReadExact(entryAt, &named, sizeof(named));
            if (named == node->offset) {
                if (grow) {
                    file.WriteAt(kFirstFreeField, &firstFree, sizeof(firstFree));
                    file.Flush();
                    file.Resize(fileSize);
                } else {
                    const FreeHead free{static_cast<uint32_t>(space.length), RecordTag::FREE, space.next};
                    file.WriteAt(space.offset, &free, sizeof(free));
                    if (rest == 0) {
                        file.Flush();
                        file.WriteAt(space.link, &space.offset, sizeof(space.offset));
                    }
                }
            }
        } catch (const std::exception& ex) {
            Host::LogWarn("[GGPK] Free space of Content.ggpk was lost: " + std::string(ex.what()));
        }
        throw;
    }

    const int64_t oldOffset = node->offset;
    const int32_t oldLength = node->length;
    for (GGPKEntry& entry : parent->entries)
        if (entry.offset == oldOffset)
            entry.offset = newOffset;
    node->offset = newOffset;
    node->length = length;
    node->dataOffset = newOffset + static_cast<int64_t>(head.size());
    node->dataLength = size;
    node->hash = hash;
    m_dirtyHashes.insert(parent);

    // 4. The archive is complete with the new record. The old one becomes free space only once
    //    the switch is on the disk; a failure here costs its space and nothing else.
    try {
        file.Flush();
        FreeSpace(file, chain, oldOffset, oldLength);
    } catch (const std::exception& ex) {
        Host::LogWarn("[GGPK] The old " + node->name + " still takes " + std::to_string(oldLength)
                      + " bytes of Content.ggpk: " + ex.what());
    }
}

bool GGPKFile::ComputeSHA256(const uint8_t* data, size_t size, uint8_t outHash[32]) {
    BCRYPT_ALG_HANDLE hAlg = nullptr;
    BCRYPT_HASH_HANDLE hHash = nullptr;
    bool ok = false;

    if (BCryptOpenAlgorithmProvider(&hAlg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) == 0) {
        if (BCryptCreateHash(hAlg, &hHash, nullptr, 0, nullptr, 0, 0) == 0) {
            if (BCryptHashData(hHash, const_cast<PUCHAR>(data),
                               static_cast<ULONG>(size), 0) == 0) {
                if (BCryptFinishHash(hHash, outHash, 32, 0) == 0) {
                    ok = true;
                }
            }
            BCryptDestroyHash(hHash);
        }
        BCryptCloseAlgorithmProvider(hAlg, 0);
    }
    return ok;
}

void GGPKFile::RenewDirectoryHash(GGPKTreeNode* dirNode, WritableFile& file) {
    // The digest of a directory: SHA-256 over its children's digests in entry order, as
    // LibGGPK3's RenewHash computes it.
    std::vector<uint8_t> combined;
    combined.reserve(dirNode->entries.size() * 32);

    for (const auto& entry : dirNode->entries) {
        bool found = false;
        for (const auto& [name, child] : dirNode->children) {
            if (child->offset == entry.offset) {
                combined.insert(combined.end(), child->hash.begin(), child->hash.end());
                found = true;
                break;
            }
        }
        if (!found) {
            // A FREE or unread record has no digest here: zeros keep the length right.
            combined.resize(combined.size() + 32, 0);
        }
    }

    ComputeSHA256(combined.data(), combined.size(), dirNode->hash.data());
    // PDIR record: length, tag, nameLength, entryCount, digest
    file.WriteAt(dirNode->offset + 16, dirNode->hash.data(), dirNode->hash.size());
}

void GGPKFile::RenewHashes(bool forceRenewRoot) {
    ThrowIfReadOnly("GGPK hash update");
    std::lock_guard<std::mutex> lock(m_writeMutex);
    std::optional<WritableFile> file;   // opened once a digest really changes

    // From the changed directories upwards, until only Root and its direct children are left.
    for (bool renewed = true; renewed;) {
        renewed = false;
        for (auto* dr : std::vector<GGPKTreeNode*>(m_dirtyHashes.begin(), m_dirtyHashes.end())) {
            if (!forceRenewRoot && (dr == m_root.get() || dr->parent == m_root.get()))
                continue;
            if (!file)
                file = OpenForWriting();
            RenewDirectoryHash(dr, *file);
            m_dirtyHashes.erase(dr);
            if (dr->parent)
                m_dirtyHashes.insert(dr->parent);
            renewed = true;
        }
    }

    if (file)
        file->Flush();

    // What is left was kept on purpose (Root and its direct children).
    m_dirtyHashes.clear();
}

} // namespace GGPK
