// Plugins/GGPKExplorer/core/SettingsFile.h
// One JSON settings file of the plugin. The host asks for a save every minute, so a file that
// could not be read must never be answered with a save of the defaults: while it is damaged or
// locked nothing is written until something in the settings really changes, and what cannot be
// read is kept next to it first. Tested by tests/SettingsFileTests.cpp.
#pragma once
#include "../../../POEFixer/core/FileIO.h"
#include "../lib/json.hpp"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <system_error>
#include <type_traits>
#include <utility>

namespace GGPKExp {

/// j[key] when it is there and of T's kind, else `fallback`: one wrong value never costs the rest.
template <class T>
T JsonValue(const nlohmann::json& j, const char* key, T fallback) {
    const auto it = j.is_object() ? j.find(key) : j.end();
    if (it == j.end()) return fallback;
    bool fits = false;
    if constexpr (std::is_same_v<T, bool>) fits = it->is_boolean();
    else if constexpr (std::is_integral_v<T>) fits = it->is_number_integer();
    else if constexpr (std::is_floating_point_v<T>) fits = it->is_number();
    else fits = it->is_string();
    return fits ? it->template get<T>() : fallback;
}

/// An integer of [low, high]; `fallback` for anything else.
inline int JsonChoice(const nlohmann::json& j, const char* key, int low, int high, int fallback) {
    const int value = JsonValue(j, key, fallback);
    return value >= low && value <= high ? value : fallback;
}

class SettingsFile {
public:
    enum class Read { Missing, Loaded, Unreadable, Corrupt };

    explicit SettingsFile(std::filesystem::path path) : m_path(std::move(path)) {}
    const std::filesystem::path& Path() const { return m_path; }

    /// `out` holds the file's object only for Loaded.
    Read Load(nlohmann::json& out) {
        m_saved.clear();
        m_held.clear();
        m_state = ReadFile(out);
        if (m_state == Read::Corrupt) Keep(L".corrupt");
        return m_state;
    }

    /// After a Load that failed: the settings the program goes on with. Save writes nothing while
    /// they stay like this, because the user never chose them.
    void HoldWhile(const nlohmann::json& settings) { m_held = Text(settings); }

    /// The last Load could not open the file (another program held it) and nothing was changed
    /// since: worth another Load.
    bool WorthAnotherLoad(const nlohmann::json& settings) const {
        return m_state == Read::Unreadable && Text(settings) == m_held;
    }

    /// Writes `settings` when they differ from what the file holds.
    bool Save(const nlohmann::json& settings) {
        const std::string text = Text(settings);
        if (m_state == Read::Unreadable || m_state == Read::Corrupt) {
            if (text == m_held) return true;
        } else if (text == m_saved && Exists()) {
            return true;
        }
        const auto now = std::chrono::steady_clock::now();
        if (m_failed && now < m_retryAt) return false;   // a full disk is not asked every time
        if (m_state == Read::Unreadable) Keep(L".unreadable");

        std::error_code ec;
        std::filesystem::create_directories(m_path.parent_path(), ec);
        m_failed = !FileIO::AtomicWrite(m_path, text);
        if (m_failed) {
            m_retryAt = now + std::chrono::seconds(10);
            return false;
        }
        m_saved = text;
        m_state = Read::Loaded;
        return true;
    }

private:
    // A path or a search text may hold bytes that are no UTF-8: replaced, not thrown at.
    static std::string Text(const nlohmann::json& settings) {
        return settings.dump(2, ' ', false, nlohmann::json::error_handler_t::replace);
    }

    bool Exists() const {
        std::error_code ec;
        return std::filesystem::exists(m_path, ec);
    }

    Read ReadFile(nlohmann::json& out) {
        std::error_code ec;
        const bool there = std::filesystem::exists(m_path, ec);
        if (ec) return Read::Unreadable;
        if (!there) return Read::Missing;
        std::ifstream in(m_path, std::ios::binary);
        if (!in.is_open()) return Read::Unreadable;
        const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        if (in.bad()) return Read::Unreadable;
        nlohmann::json parsed = nlohmann::json::parse(text, nullptr, false);
        if (!parsed.is_object()) return Read::Corrupt;
        out = std::move(parsed);
        m_saved = text;
        return Read::Loaded;
    }

    void Keep(const wchar_t* suffix) const {
        std::filesystem::path copy = m_path;
        copy += suffix;
        std::error_code ec;
        std::filesystem::copy_file(m_path, copy, std::filesystem::copy_options::overwrite_existing, ec);
    }

    std::filesystem::path m_path;
    Read m_state = Read::Missing;
    std::string m_saved;      // the text last read or written
    std::string m_held;       // after a failed Load: the settings nobody changed yet
    bool m_failed = false;
    std::chrono::steady_clock::time_point m_retryAt{};
};

} // namespace GGPKExp
