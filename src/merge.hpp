#pragma once
#include "manifest.hpp"
#include <queue>

namespace lsm {
// One cursor per run. Higher positions in the manifest shadow earlier ones.
// The optional in-memory cursor has highest priority.
class Merge {
    struct Item {
        const Entry* row;
        std::size_t source;
        bool operator<(const Item& other) const {
            if (row->key != other.row->key) return row->key > other.row->key;
            return source < other.source;
        }
    };
    std::vector<SSTable::Cursor> cursors_;
    SkipList::Cursor memory_;
    std::priority_queue<Item> heap_;

    void push(std::size_t index) {
        if (index == cursors_.size()) {
            if (auto row = memory_.current()) heap_.push({row,index});
        } else if (const auto& row = cursors_[index].current()) {
            heap_.push({&*row,index});
        }
    }
public:
    Merge(const Tables& tables, const SkipList* mem = nullptr, const std::string& start = {}) {
        cursors_.reserve(tables.size());
        for (const auto& table : tables) cursors_.emplace_back(*table,start);
        for (std::size_t i=0; i<cursors_.size(); ++i) push(i);
        if (mem) {
            memory_ = mem->lower_bound(start);
            push(cursors_.size());
        }
    }
    std::optional<Entry> next(const std::optional<std::string>& end = {}, bool retain_deletes = false) {
        while (!heap_.empty()) {
            if (end && heap_.top().row->key >= *end) break;
            Entry winner = *heap_.top().row;
            do {
                auto index = heap_.top().source;
                heap_.pop();
                if (index == cursors_.size()) memory_.advance();
                else cursors_[index].advance();
                push(index);
            } while (!heap_.empty() && heap_.top().row->key == winner.key);
            // Safe for full oldest-prefix merges and read-only scans.
            if (retain_deletes || winner.value) return winner;
        }
        return std::nullopt;
    }
};
}
