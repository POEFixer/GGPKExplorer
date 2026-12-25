#include "DatSchema.h"
#include <json.hpp>
#include <fstream>
#include <filesystem>
#include <algorithm>

namespace GGPKExp {

std::string ExtractTableName(const std::string& path) {
    const size_t slash = path.rfind('/');
    std::string name = slash == std::string::npos ? path : path.substr(slash + 1);
    const size_t dot = name.rfind('.');
    if (dot != std::string::npos) name.resize(dot);
    return name;
}

static std::string ToLowerAscii(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(),
        [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

ColumnType DatSchema::ParseColumnType(const std::string& typeStr) const {
    if (typeStr == "bool") return ColumnType::Bool;
    if (typeStr == "u8") return ColumnType::U8;
    if (typeStr == "i16") return ColumnType::I16;
    if (typeStr == "u16") return ColumnType::U16;
    if (typeStr == "i32") return ColumnType::I32;
    if (typeStr == "u32") return ColumnType::U32;
    if (typeStr == "f32") return ColumnType::F32;
    if (typeStr == "string") return ColumnType::String;
    if (typeStr == "row") return ColumnType::Row;
    if (typeStr == "foreignrow") return ColumnType::ForeignRow;
    if (typeStr == "enumrow") return ColumnType::EnumRow;
    if (typeStr == "array") return ColumnType::Array;
    return ColumnType::I32;
}

bool DatSchema::Load(const std::filesystem::path& jsonPath) {
    std::ifstream fileStream{jsonPath};
    if (!fileStream.is_open()) {
        const std::u8string shown = jsonPath.u8string();   // UTF-8, never the ANSI code page
        m_error = "Cannot open schema file: " + std::string(shown.begin(), shown.end());
        return false;
    }

    nlohmann::json root;
    try {
        fileStream >> root;
    } catch (const std::exception& e) {
        m_error = std::string("JSON parse error: ") + e.what();
        return false;
    }
    fileStream.close();

    if (!root.contains("tables") || !root["tables"].is_array()) {
        m_error = "Schema missing 'tables' array";
        return false;
    }

    m_tables.clear();

    for (const auto& tbl : root["tables"]) {
        if (!tbl.contains("name") || !tbl["name"].is_string()) continue;

        // validFor: bit 1 = PoE1, bit 2 = PoE2
        if (tbl.contains("validFor") && tbl["validFor"].is_number_integer()) {
            int validFor = tbl["validFor"].get<int>();
            if ((validFor & 2) == 0) continue;
        }

        SchemaTable st;
        st.name = tbl["name"].get<std::string>();

        if (tbl.contains("columns") && tbl["columns"].is_array()) {
            int idx = 0;
            for (const auto& colJson : tbl["columns"]) {
                ColumnDef cd;
                if (colJson.contains("name") && colJson["name"].is_string())
                    cd.name = colJson["name"].get<std::string>();
                cd.isHash = ToLowerAscii(cd.name).find("hash") != std::string::npos;

                if (colJson.contains("type") && colJson["type"].is_string())
                    cd.type = ParseColumnType(colJson["type"].get<std::string>());

                if (colJson.contains("array") && colJson["array"].is_boolean())
                    cd.isArray = colJson["array"].get<bool>();

                if (colJson.contains("interval") && colJson["interval"].is_boolean())
                    cd.isInterval = colJson["interval"].get<bool>();

                if (colJson.contains("references") && colJson["references"].is_object()) {
                    auto& ref = colJson["references"];
                    if (ref.contains("table") && ref["table"].is_string())
                        cd.refTable = ref["table"].get<std::string>();
                }

                if (colJson.contains("file") && colJson["file"].is_string())
                    cd.refFile = colJson["file"].get<std::string>();

                if (colJson.contains("files") && colJson["files"].is_array()) {
                    for (const auto& f : colJson["files"]) {
                        if (f.is_string())
                            cd.refFiles.push_back(f.get<std::string>());
                    }
                }

                cd.index = idx++;
                st.columns.push_back(std::move(cd));
            }
        }

        int totalSize = 0;
        for (const auto& c : st.columns)
            totalSize += GetColumnByteSize(c);
        st.totalRowSize = totalSize;

        std::string key = ToLowerAscii(st.name);
        m_tables[std::move(key)] = std::move(st);
    }

    m_loaded = true;
    return true;
}

const SchemaTable* DatSchema::FindTable(const std::string& datFileName) const {
    auto it = m_tables.find(ToLowerAscii(datFileName));
    return (it != m_tables.end()) ? &it->second : nullptr;
}

} // namespace GGPKExp
