#pragma once
#include "common.h"
#include <vector>
#include <random>
#include <memory>
#include <cassert>

namespace tkv {

// In-memory sorted structure backing the active memtable.
// Classic skip list: O(log n) expected insert, O(log n) expected seek.
// Chosen over a std::map/red-black tree because skip lists give lock-free
// read paths under concurrent writers much more easily (not implemented
// here, but it's the reason real LSM engines like LevelDB/RocksDB use them).
class SkipList {
public:
    explicit SkipList(int max_level = 16, double p = 0.5)
        : max_level_(max_level), p_(p), rng_(std::random_device{}()),
          dist_(0.0, 1.0) {
        head_ = std::make_unique<Node>(Entry{}, max_level_);
        level_ = 1;
    }

    void insert(const Entry& e) {
        std::vector<Node*> update(max_level_, nullptr);
        Node* cur = head_.get();
        for (int i = level_ - 1; i >= 0; --i) {
            while (cur->forward[i] && order_(cur->forward[i]->entry, e)) {
                cur = cur->forward[i];
            }
            update[i] = cur;
        }
        int lvl = randomLevel();
        if (lvl > level_) {
            for (int i = level_; i < lvl; ++i) update[i] = head_.get();
            level_ = lvl;
        }
        auto node = std::make_unique<Node>(e, max_level_);
        Node* raw = node.get();
        for (int i = 0; i < lvl; ++i) {
            raw->forward[i] = update[i]->forward[i];
            update[i]->forward[i] = raw;
        }
        owned_.push_back(std::move(node));
        ++size_;
        approx_bytes_ += e.key.size() + e.value.size() + sizeof(Entry);
    }

    // Returns the newest version of `key` with ts <= as_of, if any.
    GetResult get(const std::string& key, Timestamp as_of) const {
        Node* cur = head_.get();
        for (int i = level_ - 1; i >= 0; --i) {
            while (cur->forward[i] && cur->forward[i]->entry.key < key) {
                cur = cur->forward[i];
            }
        }
        cur = cur->forward[0];
        while (cur && cur->entry.key == key) {
            if (cur->entry.ts <= as_of) {
                GetResult r;
                r.found = true;
                r.deleted = cur->entry.deleted;
                r.value = cur->entry.value;
                r.ts = cur->entry.ts;
                return r;
            }
            cur = cur->forward[0];
        }
        return GetResult{};
    }

    // Drains all entries in sorted order (used when flushing to an SSTable).
    std::vector<Entry> drain() const {
        std::vector<Entry> out;
        out.reserve(size_);
        Node* cur = head_->forward[0];
        while (cur) {
            out.push_back(cur->entry);
            cur = cur->forward[0];
        }
        return out;
    }

    size_t size() const { return size_; }
    size_t approxBytes() const { return approx_bytes_; }

private:
    struct Node {
        Entry entry;
        std::vector<Node*> forward;
        Node(Entry e, int levels) : entry(std::move(e)), forward(levels, nullptr) {}
    };

    int randomLevel() {
        int lvl = 1;
        while (dist_(rng_) < p_ && lvl < max_level_) ++lvl;
        return lvl;
    }

    EntryOrder order_;
    std::unique_ptr<Node> head_;
    std::vector<std::unique_ptr<Node>> owned_;
    int max_level_;
    int level_;
    double p_;
    mutable std::mt19937 rng_;
    mutable std::uniform_real_distribution<double> dist_;
    size_t size_ = 0;
    size_t approx_bytes_ = 0;
};

} // namespace tkv
