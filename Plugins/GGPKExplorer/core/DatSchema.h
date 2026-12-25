#pragma once
#include "DatParser.h"
#include <string>
#include <vector>
#include <unordered_map>
#include <filesystem>

namespace GGPKExp {

struct SchemaTable {
    std::string name;
    std::vector<ColumnDef> columns;
    int totalRowSize = 0;
};

class DatSchema {
public:
    // Never pass path::string() on the way here: it goes through the ANSI code page and throws for
    // a folder name that has no form in it.
    bool Load(const std::filesystem::path& jsonPath);
    bool IsLoaded() const { return m_loaded; }
    const SchemaTable* FindTable(const std::string& datFileName) const;
    /// Every table, by its lower-case name.
    const std::unordered_map<std::string, SchemaTable>& Tables() const { return m_tables; }
    const std::string& GetError() const { return m_error; }
    // Records a load that an exception ended (`what`: its message or nullptr): not loaded, the
    // reason in GetError().
    void FailUnexpected(const char* what) {
        m_tables.clear();
        m_loaded = false;
        m_error = std::string("Unexpected error while reading the schema") + (what && *what ? std::string(": ") + what : "");
    }

private:
    std::unordered_map<std::string, SchemaTable> m_tables;
    bool m_loaded = false;
    std::string m_error;
    ColumnType ParseColumnType(const std::string& typeStr) const;
};

/// "Foo" for ".../Foo.datc64": the schema's table name of an archive path (UTF-8, '/').
std::string ExtractTableName(const std::string& path);

} // namespace GGPKExp
