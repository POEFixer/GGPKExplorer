#pragma once
#include "IBundleFactory.h"
#include "Bundle.h"
#include "BundleRecord.h"
#include <string>

namespace GGPK {

/// Factory for bundles stored on disk (Steam/Epic installation).
/// The base directory is the "Bundles2" folder containing _.index.bin (UTF-8 path).
class DriveBundleFactory : public IBundleFactory {
public:
    explicit DriveBundleFactory(const std::string& baseDirectory) {
        m_baseDir = PathToUtf8(Utf8Path(baseDirectory).make_preferred());
        if (!m_baseDir.empty() && m_baseDir.back() != '\\' && m_baseDir.back() != '/')
            m_baseDir += '\\';
    }

    std::unique_ptr<Bundle> GetBundle(BundleRecord* record) override {
        std::string path = m_baseDir + record->GetPath();
        return std::make_unique<Bundle>(path, record);
    }

    std::unique_ptr<Bundle> OpenForRead(BundleRecord* record) override {
        return std::make_unique<Bundle>(m_baseDir + record->GetPath(), nullptr, OpenMode::ReadOnly);
    }

    void CreateBundle(const std::string& bundlePath) override { CreateBundleFile(m_baseDir + bundlePath); }

    bool DeleteBundle(const std::string& bundlePath) override { return DeleteBundleFile(m_baseDir + bundlePath); }

private:
    std::string m_baseDir;
};

} // namespace GGPK
