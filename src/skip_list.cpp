#include "lsm/skip_list.hpp"
#include <utility>
namespace lsm {
SkipList::SkipList() : rng_(std::random_device{}()) {}
SkipList::~SkipList() { clear(); }
std::size_t SkipList::random_height() {
    std::size_t h = 1;
    while (h < max_height && (rng_() & 3U) == 0) ++h; // p = 1/4
    return h;
}
const Entry* SkipList::find(const std::string& key) const {
    auto candidate = lower_bound(key).current();
    return candidate && candidate->key == key ? candidate : nullptr;
}
const Entry* SkipList::Cursor::current() const { return node_ ? &node_->entry : nullptr; }
void SkipList::Cursor::advance() { if (node_) node_ = node_->next[0]; }
SkipList::Cursor SkipList::lower_bound(const std::string& key) const {
    Node* current = nullptr;
    for (std::size_t i = height_; i-- > 0;) {
        Node* next = current ? current->next[i] : head_[i];
        while (next && next->entry.key < key) {
            current = next;
            next = current->next[i];
        }
    }
    Cursor c;
    c.node_ = current ? current->next[0] : head_[0];
    return c;
}
void SkipList::upsert(Entry entry) {
    std::array<Node*, max_height> prev{};
    Node* current = nullptr;
    for (std::size_t i = height_; i-- > 0;) {
        Node* next = current ? current->next[i] : head_[i];
        while (next && next->entry.key < entry.key) {
            current = next;
            next = current->next[i];
        }
        prev[i] = current;
    }
    Node* candidate = prev[0] ? prev[0]->next[0] : head_[0];
    if (candidate && candidate->entry.key == entry.key) {
        bytes_ -= candidate->entry.bytes();
        candidate->entry.value = std::move(entry.value);
        bytes_ += candidate->entry.bytes();
        return;
    }
    const auto h = random_height();
    Node* node = new Node(std::move(entry), h);
    for (std::size_t i = 0; i < h; ++i) {
        Node*& link = prev[i] ? prev[i]->next[i] : head_[i];
        node->next[i] = link;
        link = node;
    }
    if (h > height_) height_ = h;
    ++size_;
    bytes_ += node->entry.bytes();
}
std::vector<Entry> SkipList::entries() const {
    std::vector<Entry> out;
    out.reserve(size_);
    for (auto* n = head_[0]; n; n = n->next[0]) out.push_back(n->entry);
    return out;
}
void SkipList::clear() noexcept {
    Node* n = head_[0];
    while (n) {
        auto* next = n->next[0];
        delete n;
        n = next;
    }
    head_.fill(nullptr);
    height_ = 1; size_ = 0; bytes_ = 0;
}
}
