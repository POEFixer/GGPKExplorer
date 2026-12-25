// Plugins/GGPKExplorer/ui/FlushGate.h
// When the files written into the archive's buffer are saved to disk. A save that failed is not
// repeated by itself: only a new write or the user's "Save again" starts the next one. STL only:
// tests/UiLogicTests.cpp checks it.
#pragma once
#include <cstdint>
#include <string>
#include <utility>

namespace GGPKExp {

class FlushGate {
public:
    // `writes` is GGPKManager's count of files written since the program started.
    bool ShouldStart(bool pendingWrites, uint64_t writes, bool jobRunning) const {
        if (!pendingWrites || jobRunning || m_running) return false;
        return m_error.empty() || m_retry || writes != m_failedAt;
    }

    void Started(uint64_t writes) {
        m_running = true;
        m_retry = false;
        m_startedAt = writes;
    }

    void Finished(std::string error) {
        m_running = false;
        m_error = std::move(error);
        m_failedAt = m_startedAt;
    }

    void Retry() { m_retry = true; }

    bool Running() const { return m_running; }
    // Why the last save failed; empty when it did not.
    const std::string& Error() const { return m_error; }

    void Reset() { *this = FlushGate{}; }

private:
    bool m_running = false;
    bool m_retry = false;
    uint64_t m_startedAt = 0;
    uint64_t m_failedAt = 0;
    std::string m_error;
};

} // namespace GGPKExp
