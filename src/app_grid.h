#pragma once

#include <algorithm>
#include <string>
#include <vector>
#include <base/json.h>

// Grid positions and result indices differ: a suggested app also belongs to
// its category. Keep the original index for preview, launch and usage tracking.
class AppGrid {
    struct Group {
        std::string title;
        std::vector<int> items;
        bool suggested = false;
    };
    std::vector<Group> groups;
    int m_cols = cols;
    int m_overviewRows = 3;
    int m_expandedRows = 4;
    int expanded = -1;
    int line = 0, column = 0, offset = 0;

    int count(int row) const {
        if (overview()) return std::min(m_cols, int(groups[row].items.size()));
        return std::min(m_cols, int(groups[expanded].items.size()) - row*m_cols);
    }
    int lines() const {
        return overview() ? int(groups.size()) : (int(groups[expanded].items.size())+m_cols-1)/m_cols;
    }
    void position(int row, int col) {
        line = std::clamp(row, 0, lines()-1);
        column = std::clamp(col, 0, count(line)-1);
        offset = std::clamp(offset, std::max(0, line-page()+1), line);
    }
public:
    static constexpr int cols = 5;
    AppGrid() = default;
    AppGrid(int columnCount, int overviewRows, int expandedRows)
        : m_cols(columnCount), m_overviewRows(overviewRows), m_expandedRows(expandedRows) {}
    int columnCount() const { return m_cols; }
    bool empty() const { return groups.empty(); }
    bool overview() const { return expanded < 0; }
    int page() const { return overview() ? m_overviewRows : m_expandedRows; }
    int visibleLines() const { return std::min(page(), lines()-offset); }
    int slot() const { return (line-offset)*m_cols+column; }
    int index(int slot) const {
        int row = offset+slot/m_cols, col = slot%m_cols;
        if (row >= lines() || col >= count(row)) return -1;
        return overview() ? groups[row].items[col] : groups[expanded].items[row*m_cols+col];
    }
    int current() const { return index(slot()); }
    const std::string& title(int row) const { return groups[overview() ? row+offset : expanded].title; }
    bool suggested(int row) const { return groups[overview() ? row+offset : expanded].suggested; }
    bool more(int row) const { return overview() && int(groups[row+offset].items.size())>m_cols; }
    void load(const cutefish::base::json::Value& sections, int total) {
        // Preserve the configured grid dimensions across reloads.
        const int keepCols = m_cols;
        const int keepOverview = m_overviewRows;
        const int keepExpanded = m_expandedRows;
        *this = AppGrid(keepCols, keepOverview, keepExpanded);
        for (const auto& section : sections.toArray()) {
            Group group{section["title"].toString(), {}, section["suggested"].toBool()};
            for (const auto& item : section["items"].toArray()) {
                int id = item.toInt();
                if (id >= 0 && id < total) group.items.push_back(id);
            }
            if (!group.items.empty()) groups.push_back(std::move(group));
        }
    }
    void focus(int result) {
        expanded = -1;
        for (int i=0; i<lines(); ++i) {
            const auto& items = groups[i].items;
            auto it = std::find(items.begin(), items.end(), result);
            if (it == items.end()) continue;
            int n = int(it-items.begin());
            if (n>=m_cols) expanded=i;
            position(overview() ? i : n/m_cols, n%m_cols);
            return;
        }
    }
    void open(int row) {
        expanded = offset+row;
        position(0,0);
    }
    void back() {
        int group = expanded;
        expanded = -1;
        position(group, column);
    }
    void pick(int slot) { position(offset+slot/m_cols, slot%m_cols); }
    void move(int rows, int cells) {
        int col = column+cells;
        if (col<0 && line>0) position(line-1,m_cols-1);
        else if (col>=count(line) && line+1<lines()) position(line+1,0);
        else position(line+rows,col);
    }
};
