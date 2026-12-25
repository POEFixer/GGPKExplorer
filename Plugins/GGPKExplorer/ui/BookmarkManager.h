#pragma once
#include "../core/VirtualTree.h"
#include <string>

namespace GGPKExp {

class BookmarkManager {
public:
    void Open() { m_showBookmarkManager = true; }
    void Close() { m_showBookmarkManager = false; }

    /// The path whose Go button was pressed, else empty.
    std::string Render(VirtualTree& tree);

private:
    bool m_showBookmarkManager = false;
    char m_bookmarkFilter[256] = {};
};

} // namespace GGPKExp
