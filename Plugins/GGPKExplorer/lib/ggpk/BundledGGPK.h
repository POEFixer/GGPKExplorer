#pragma once
#include "GGPK.h"
#include "GGPKBundleFactory.h"
#include "Index.h"
#include <cstring>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace GGPK {

/// Content.ggpk of a standalone client with the index inside it (Bundles2/_.index.bin).
class BundledGGPK {
public:
    /// Open a Content.ggpk file (UTF-8 path) and parse the internal bundle index.
    /// ReadWrite: read-write with a read-only fallback when that is refused (the running
    /// game); ReadOnly: never asks for write access. A read-only GGPK makes the Index
    /// read-only too: FileRecord::Write and SaveIndex throw a clear error.
    explicit BundledGGPK(const std::string& filePath, bool parsePaths = true,
                         OpenMode mode = OpenMode::ReadWrite) {
        m_ggpk = std::make_unique<GGPKFile>(filePath, mode);

        auto* root = m_ggpk->GetRoot();
        auto* bundles2 = root->FindChild("Bundles2");
        if (!bundles2 || !bundles2->isDirectory)
            throw std::runtime_error("Cannot find directory 'Bundles2' in GGPK");

        auto* indexNode = bundles2->FindChild("_.index.bin");
        if (!indexNode || indexNode->isDirectory)
            throw std::runtime_error("Cannot find file 'Bundles2/_.index.bin' in GGPK");

        auto factory = std::make_unique<GGPKBundleFactory>(m_ggpk.get(), bundles2);

        m_storage = std::make_unique<IndexRecord>(*m_ggpk, *indexNode);
        m_index = std::make_unique<Index>(*m_storage, parsePaths, std::move(factory),
                                          m_ggpk->IsReadOnly() ? OpenMode::ReadOnly : OpenMode::ReadWrite);
        if (m_ggpk->IsReadOnly())
            m_index->MarkReadOnly("Content.ggpk is open read-only: " + m_ggpk->GetReadOnlyReason());
    }

    ~BundledGGPK() = default;

    BundledGGPK(const BundledGGPK&) = delete;
    BundledGGPK& operator=(const BundledGGPK&) = delete;

    GGPKFile* GetGGPK() { return m_ggpk.get(); }

    Index* GetIndex() { return m_index.get(); }

    /// Index::Save with a choice of the index record's stored digest. The hashes of Root and of
    /// its direct child directories stay as they are. Smoother passes PreserveStored, so that a
    /// comparison with the stored baseline digest stays equal (POEFixer/Smoother/README.md); a
    /// full rehash of the payload still sees the edit.
    void SaveIndex(RecordHashMode hashMode = RecordHashMode::Recompute) {
        m_storage->hashMode = hashMode;
        m_index->Save();
    }

private:
    /// Bundles2/_.index.bin as the Index's storage: a FILE record of Content.ggpk.
    class IndexRecord : public IIndexStorage {
    public:
        IndexRecord(GGPKFile& ggpk, GGPKTreeNode& node) : m_ggpk(ggpk), m_node(node) {}

        RecordHashMode hashMode = RecordHashMode::Recompute;

        std::vector<uint8_t> Read() override {
            auto bytes = m_ggpk.ReadBundleBytes(&m_node);
            RememberHead(bytes);
            return bytes;
        }

        bool IsCurrent() const override {
            if (!m_ggpk.IsNodeCurrent(&m_node))
                return false;
            // Its place alone does not tell: older versions wrote a new index over the old one.
            std::vector<uint8_t> head(m_head.size());
            m_ggpk.ReadExact(m_node.dataOffset, head.data(), head.size());
            return head == m_head;
        }

        void Replace(const std::vector<uint8_t>& bundleBytes) override {
            m_ggpk.ReplaceFileContent(&m_node, bundleBytes.data(), static_cast<int32_t>(bundleBytes.size()),
                                      m_node.parent, hashMode);
            RememberHead(bundleBytes);
            // Root and its direct children (Bundles2 among them) keep their hashes.
            m_ggpk.RenewHashes(/*forceRenewRoot=*/false);
        }

    private:
        /// The header and the chunk size table: about 3 KB that change with the index.
        void RememberHead(const std::vector<uint8_t>& bundleBytes) {
            BundleHeader header;
            std::memcpy(&header, bundleBytes.data(), sizeof(header));
            m_head.assign(bundleBytes.begin(), bundleBytes.begin() + 3 * sizeof(int32_t) + header.head_size);
        }

        GGPKFile& m_ggpk;
        GGPKTreeNode& m_node;
        std::vector<uint8_t> m_head;
    };

    std::unique_ptr<GGPKFile> m_ggpk;
    std::unique_ptr<IndexRecord> m_storage;
    std::unique_ptr<Index> m_index;
};

} // namespace GGPK
