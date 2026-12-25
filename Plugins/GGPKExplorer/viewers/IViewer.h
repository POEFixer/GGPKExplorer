#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace GGPKExp {

class IViewer {
public:
    virtual ~IViewer() = default;

    virtual void LoadData(std::vector<uint8_t> data, const std::string& path) = 0;
    virtual void Clear() = 0;
    virtual void Render() = 0;

    bool IsLoaded() const { return m_loaded; }

    // A link to another file that was clicked in the viewer: ContentPanel takes it after Render.
    // The row is -1 for a link that names only a file.
    virtual bool HasPendingNavigation() const { return false; }
    virtual std::string TakePendingNavigation() { return {}; }
    virtual int TakePendingNavRow() { return -1; }

protected:
    bool m_loaded = false;
    std::string m_error;
};

} // namespace GGPKExp
