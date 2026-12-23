#pragma once

#include <algorithm>
#include <string>
#include <vector>
#include <base/json.h>

// Visual slots preserve the original IPC ids across sorting and filtering.
class FlowGrid {
    struct Category {
        std::string title;
        std::vector<int> ids;
    };
    std::vector<Category> groups;
    std::vector<int> suggestions, all, cells;
    int columns, page;
    int cursor = 0, offset = 0, category = -1;

    void rebuild() {
        cells.clear();
        if (overview()) cells = suggestions;
        const auto& ids = overview() ? all : groups[category].ids;
        // Leave the last two items together when a full row would orphan one.
        for (size_t i = 0; i < ids.size(); ++i) {
            if (ids.size() - i == 2 && int(cells.size()) % columns == columns - 1)
                cells.push_back(-1);
            cells.push_back(ids[i]);
        }
        cursor = offset = 0;
    }
    void position(int next) {
        if (cells.empty()) return;
        cursor = std::clamp(next, 0, int(cells.size()) - 1);
        if (cells[cursor] < 0) --cursor;
        const int row = cursor / columns;
        offset = std::clamp(offset, std::max(0, row-page+1), row);
    }
public:
    FlowGrid(int cols, int rows) : columns(cols), page(rows) {}
    void load(const cutefish::base::json::Value& sections, int total) {
        *this = FlowGrid(columns, page);
        std::vector<bool> seen(total);
        for (const auto& section : sections.toArray()) {
            Category group{section["title"].toString(), {}};
            const bool recommended = section["suggested"].toBool();
            for (const auto& item : section["items"].toArray()) {
                const int id = item.toInt();
                if (id < 0 || id >= total) continue;
                if (recommended) {
                    if (int(suggestions.size()) < columns) suggestions.push_back(id);
                } else {
                    group.ids.push_back(id);
                    if (!seen[id]) all.push_back(id);
                    seen[id] = true;
                }
            }
            if (!group.ids.empty()) groups.push_back(std::move(group));
        }
        if (int(suggestions.size()) < columns || total <= columns + 1)
            suggestions.clear();
        for (int i = 0; i < total; ++i)
            if (!seen[i]) all.push_back(i);
        std::erase_if(all, [&](int id) {
            return std::find(suggestions.begin(), suggestions.end(), id) != suggestions.end();
        });
        rebuild();
    }
    bool empty() const { return cells.empty(); }
    bool overview() const { return category < 0; }
    bool divider() const { return overview() && !suggestions.empty() && offset == 0; }
    bool hasSuggestions() const { return overview() && !suggestions.empty(); }
    int active() const { return category; }
    int categories() const { return int(groups.size()); }
    const std::string& title(int i) const { return groups[i].title; }
    int lines() const { return (int(cells.size()) + columns - 1) / columns; }
    int cellCount() const { return int(cells.size()); }
    int at(int absSlot) const { return absSlot >= 0 && absSlot < int(cells.size()) ? cells[absSlot] : -1; }
    int cursorSlot() const { return cursor; }
    int firstRow() const { return offset; }
    int slot() const { return cursor - offset * columns; }
    int index(int slot) const {
        const int i = offset * columns + slot;
        return i >= 0 && i < int(cells.size()) ? cells[i] : -1;
    }
    int current() const { return index(slot()); }
    void pick(int slot) { if (index(slot) >= 0) position(offset * columns + slot); }
    void open(int i) {
        if (i < -1 || i >= categories()) return;
        category = i;
        rebuild();
    }
    void focus(int result) {
        auto it = std::find(cells.begin(), cells.end(), result);
        if (it == cells.end() && !overview()) {
            open(-1);
            it = std::find(cells.begin(), cells.end(), result);
        }
        if (it != cells.end()) position(int(it - cells.begin()));
    }
    void back() {
        const int result = current();
        open(-1);
        focus(result);
    }
    void expandCurrent() {
        const int result = current();
        for (int i = 0; i < categories(); ++i) {
            const auto& ids = groups[i].ids;
            if (std::find(ids.begin(), ids.end(), result) == ids.end()) continue;
            open(i);
            focus(result);
            return;
        }
    }
    void move(int rows, int dx) {
        if (empty()) return;
        int next = cursor + rows*columns + dx;
        if (dx && next >= 0 && next < int(cells.size()) && cells[next] < 0)
            next += dx;
        if (rows && cursor/columns + rows < 0) next = cursor % columns;
        if (rows > 0 && cursor/columns == lines()-1) return;
        position(next);
    }
};
