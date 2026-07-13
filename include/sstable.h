#pragma once
#include "common.h"
#include "bloom_filter.h"
#include <string>
#include <vector>
#include <cstdint>

namespace tkv {

// An SSTable ("Sorted String Table") is an immutable file holding a sorted
// run of Entry records. Once written it is never mutated -- only merged
// with other SSTables during compaction. This is what makes LSM writes
// sequential (fast) even though the logical data is a sorted map.
//
// On-disk layout:
//   [ data section  ] sorted Entry records
//   [ index section ] sparse index: every INDEX_INTERVAL-th key -> offset
//   [ bloom section ] serialized bloom filter bitset
//   [ footer, fixed size ] offsets/sizes of the sections above
class SSTable {
public:
    static constexpr int INDEX_INTERVAL = 16;

    // Writes `entries` (must already be sorted key asc / ts desc) to `path`.
    static void write(const std::string& path, const std::vector<Entry>& entries);

    // Opens an existing SSTable file, loading only its sparse index and
    // bloom filter into memory (the data section stays on disk).
    static SSTable open(const std::string& path);

    GetResult get(const std::string& key, Timestamp as_of) const;

    // Reads every entry back out, for compaction merges.
    std::vector<Entry> readAll() const;

    const std::string& path() const { return path_; }
    uint64_t entryCount() const { return entry_count_; }
    uint64_t minTs() const { return min_ts_; }
    uint64_t maxTs() const { return max_ts_; }

private:
    struct IndexEntry { std::string key; uint64_t offset; };

    std::string path_;
    std::vector<IndexEntry> index_;
    BloomFilter bloom_;
    uint64_t entry_count_ = 0;
    uint64_t min_ts_ = TS_MAX;
    uint64_t max_ts_ = 0;
    uint64_t data_size_ = 0; // byte offset where the data section ends -- reads must never scan past this
};

} // namespace tkv
