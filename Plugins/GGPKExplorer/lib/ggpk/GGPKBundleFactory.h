#pragma once
#include "IBundleFactory.h"
#include "GGPK.h"
#include "Bundle.h"
#include "BundleRecord.h"
#include <filesystem>
#include <list>
#include <mutex>
#include <stdexcept>
#include <unordered_map>

namespace GGPK {

/// Bundles of a standalone client. Custom bundles (LibGGPK3/*) are files beside Content.ggpk, in
/// Bundles2/; a bundle found there is used, every other one is read from inside Content.ggpk (a
/// sub-stream, not copied whole). Thread-safe: the node LRU and the on-disk cache are guarded.
class GGPKBundleFactory : public IBundleFactory {
public:
    GGPKBundleFactory(GGPKFile* ggpk, GGPKTreeNode* bundles2Dir)
        : m_ggpk(ggpk), m_bundles2(bundles2Dir) {
        m_diskBundles2 = PathToUtf8(Utf8Path(m_ggpk->GetFilePath()).parent_path()) + "/Bundles2/";
    }

    /// Write path: looks at the disk afresh on every call.
    std::unique_ptr<Bundle> GetBundle(BundleRecord* record) override {
        std::string diskPath = m_diskBundles2 + record->GetPath();
        if (std::filesystem::exists(Utf8Path(diskPath))) {
            return std::make_unique<Bundle>(diskPath, record);
        }
        const auto location = Locate(record);
        return std::make_unique<Bundle>(*m_ggpk, location.dataOffset, location.dataLength, record);
    }

    /// Read path: whether a bundle exists on disk is looked up once per record (forgotten
    /// whenever this factory creates or deletes a bundle file).
    std::unique_ptr<Bundle> OpenForRead(BundleRecord* record) override {
        std::string diskPath = m_diskBundles2 + record->GetPath();
        if (IsOnDisk(record, diskPath))
            return std::make_unique<Bundle>(diskPath, nullptr, OpenMode::ReadOnly);
        const auto location = Locate(record);
        return std::make_unique<Bundle>(*m_ggpk, location.dataOffset, location.dataLength, nullptr);
    }

    void CreateBundle(const std::string& bundlePath) override {
        CreateBundleFile(m_diskBundles2 + bundlePath);
        ForgetDisk();
    }

    bool DeleteBundle(const std::string& bundlePath) override {
        const bool deleted = DeleteBundleFile(m_diskBundles2 + bundlePath);
        ForgetDisk();
        return deleted;
    }

private:
    static constexpr size_t MAX_CACHE_SIZE = 32;

    struct CachedNodeInfo {
        int64_t dataOffset;
        int32_t dataLength;
    };

    /// Where the record's bundle lies inside Content.ggpk (LRU of node lookups).
    CachedNodeInfo Locate(BundleRecord* record) {
        std::lock_guard<std::mutex> lock(m_cacheMutex);
        auto it = m_cacheMap.find(record);
        if (it != m_cacheMap.end()) {
            m_cacheOrder.splice(m_cacheOrder.begin(), m_cacheOrder, it->second);
            return it->second->second;
        }
        auto* node = m_bundles2->FindByPath(record->GetPath());
        if (!node || node->isDirectory)
            throw std::runtime_error("Cannot find bundle: Bundles2/"
                                     + record->GetPath() + " in GGPK");

        if (m_cacheOrder.size() >= MAX_CACHE_SIZE) {
            auto last = std::prev(m_cacheOrder.end());
            m_cacheMap.erase(last->first);
            m_cacheOrder.erase(last);
        }

        CachedNodeInfo info{node->dataOffset, node->dataLength};
        m_cacheOrder.emplace_front(record, info);
        m_cacheMap[record] = m_cacheOrder.begin();
        return info;
    }

    bool IsOnDisk(BundleRecord* record, const std::string& diskPath) {
        uint64_t generation;
        {
            std::lock_guard<std::mutex> lock(m_diskMutex);
            auto it = m_onDisk.find(record);
            if (it != m_onDisk.end())
                return it->second;
            generation = m_diskGeneration;
        }
        std::error_code ec;
        const bool exists = std::filesystem::exists(Utf8Path(diskPath), ec) && !ec;
        std::lock_guard<std::mutex> lock(m_diskMutex);
        if (generation == m_diskGeneration)   // no bundle file created/deleted meanwhile
            m_onDisk[record] = exists;
        return exists;
    }

    void ForgetDisk() {
        std::lock_guard<std::mutex> lock(m_diskMutex);
        m_onDisk.clear();
        ++m_diskGeneration;
    }

    using CacheEntry = std::pair<BundleRecord*, CachedNodeInfo>;
    std::mutex m_cacheMutex;
    std::list<CacheEntry> m_cacheOrder;
    std::unordered_map<BundleRecord*, std::list<CacheEntry>::iterator> m_cacheMap;

    std::mutex m_diskMutex;
    std::unordered_map<BundleRecord*, bool> m_onDisk;
    uint64_t m_diskGeneration = 0;

    GGPKFile* m_ggpk;
    GGPKTreeNode* m_bundles2;
    std::string m_diskBundles2;
};

} // namespace GGPK
