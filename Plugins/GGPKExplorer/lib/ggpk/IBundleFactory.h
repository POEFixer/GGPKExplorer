#pragma once
#include <memory>
#include <string>

namespace GGPK {

class Bundle;
class BundleRecord;

/// Finds, creates and deletes bundle files. Implementations: DriveBundleFactory (Steam, Epic),
/// GGPKBundleFactory (standalone client).
class IBundleFactory {
public:
    virtual ~IBundleFactory() = default;

    /// The write path's open: OpenMode::ReadWrite, the header read afresh.
    virtual std::unique_ptr<Bundle> GetBundle(BundleRecord* record) = 0;

    /// Opens a bundle for reading only: never asks for write access, may be shared by
    /// concurrent readers, never handed to the write path. The returned bundle carries no
    /// record (the caller updates the record's uncompressed size). Default: GetBundle.
    virtual std::unique_ptr<Bundle> OpenForRead(BundleRecord* record) { return GetBundle(record); }

    /// Creates a new, valid and empty bundle file at the given relative path (ends with
    /// ".bundle.bin"), its folders included; GetBundle opens it.
    virtual void CreateBundle(const std::string& bundlePath) = 0;

    /// True when the file was removed. Best effort: never throws.
    virtual bool DeleteBundle(const std::string& bundlePath) = 0;
};

} // namespace GGPK
