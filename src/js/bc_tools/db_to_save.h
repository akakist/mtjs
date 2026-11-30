#pragma once
#include <map>
#include <string>
#include <set>
// #include "cellable.h"
struct _db_to_save
{
    std::map<std::string, std::string> cells;
    /// Ключи, которые надо удалить в том же батче (например кеш после блока).
    /// Атомарно с записью cells — либо всё, либо ничего.
    std::set<std::string> erases;
    size_t size() const {
        size_t sz = 0;
        for (auto& z : cells)   { sz += z.first.size(); sz += z.second.size(); }
        return sz;
    }
    size_t size_leaves() const {
        size_t sz = 0;
        for (auto& z : cells)   { if (z.first.size() == 32) { sz += z.first.size(); sz += z.second.size(); } }
        return sz;
    }
    void clear() { cells.clear(); erases.clear(); }
    void erase(const std::string& k) { erases.insert(k); }

    void add(const std::string &dbid, const std::string &body) {
        cells[dbid]=body;
    }
    void add(_db_to_save& d) {
        for (auto& z : d.cells)   cells[z.first] = z.second;
    }
};

