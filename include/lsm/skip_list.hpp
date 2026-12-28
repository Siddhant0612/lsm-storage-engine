#pragma once
#include <array>
#include <cstddef>
#include <optional>
#include <random>
#include <string>
#include <vector>
#include <utility>

namespace lsm {
// An absent value is a tombstone; an empty string is a valid value.
struct Entry {
    std::string key;
    std::optional<std::string> value;
    std::size_t bytes() const noexcept { return key.size() + (value ? value->size() : 0) + 32; }
};

class SkipList {
    struct Node;
public:
    static constexpr std::size_t max_height = 20;
    SkipList();
    ~SkipList();
    SkipList(const SkipList&) = delete;
    SkipList& operator=(const SkipList&) = delete;
    void upsert(Entry entry);
    const Entry* find(const std::string& key) const;
    std::vector<Entry> entries() const;
    class Cursor {
    public:
        const Entry* current() const;
        void advance();
    private:
        friend class SkipList;
        const Node* node_ = nullptr;
    };
    Cursor lower_bound(const std::string& key) const;
    void clear() noexcept;
    std::size_t size() const noexcept { return size_; }
    std::size_t bytes() const noexcept { return bytes_; }
private:
    struct Node {
        explicit Node(Entry e, std::size_t h) : entry(std::move(e)), next(h, nullptr) {}
        Entry entry;
        std::vector<Node*> next;
    };
    std::array<Node*, max_height> head_{};
    std::size_t height_ = 1, size_ = 0, bytes_ = 0;
    std::mt19937 rng_;
    std::size_t random_height();
};
}
