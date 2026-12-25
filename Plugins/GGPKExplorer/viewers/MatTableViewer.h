#pragma once
#include "IViewer.h"
#include <string>
#include <vector>
#include <cstdint>
#include "../core/parsers/MatTableParser.h"

namespace GGPKExp {

class MatTableViewer : public IViewer {
public:
    void LoadData(std::vector<uint8_t> data, const std::string& path) override;
    void Clear() override;
    void Render() override;

private:
    Parsers::MatTableData m_tableData;
    std::string m_filename;

    // Section 1
    char m_matsSearch[128] = {};
    std::vector<int> m_matsFiltered;          // indices into m_tableData.mats
    bool m_matsDirty = true;
    bool m_matsUnsorted = true;               // the filter was rebuilt: file order, not the header's

    // Section 2
    char m_combosSearch[128] = {};
    std::vector<int> m_combosFiltered;        // indices into m_tableData.combos
    bool m_combosDirty = true;
    bool m_combosUnsorted = true;
    bool m_hideNullCombos = true;              // null markers: paramCount == 0

    void RebuildMatsFilter();
    void RebuildCombosFilter();
    void SortMats(int column, bool ascending);
    void SortCombos(int column, bool ascending);

    void RenderOverview();
    void RenderMatsTab();
    void RenderCombosTab();
    void RenderParamsTab();
};

} // namespace GGPKExp
