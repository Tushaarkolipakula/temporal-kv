#pragma once
#include "common.h"
#include "skiplist.h"
#include "wal.h"
#include "sstable.h"
#include <string>
#include <vector>
#include <memory>
#include <atomic>
#include <mutex>

namespace tkv {

struct EngineOptions {
    size_t memtable_flush_threshold_bytes = 4 * 1024 * 1024; // 4 MB
    size_t l0_compaction_trigger = 4;   // merge when this many SSTables pile up
};

struct EngineStats {
    size_t memtable_entries = 0;
    size_t sstable_count = 0;
    uint64_t flush_count = 0;
    uint64_t compaction_count = 0;
};

// Ties everything together: writes go to the WAL then the in-memory
// skip list; reads consult the memtable then every on-disk SSTable
// newest-first; once the memtable grows past a threshold it is flushed
// to a new SSTable, and once too many small SSTables accumulate they are
// compacted (k-way merged) into one, which is what keeps read
// amplification bounded over time.
class LSMEngine {
public:
    explicit LSMEngine(const std::string& data_dir, EngineOptions opts = {});

    void put(const std::string& key, const std::string& value);
    void remove(const std::string& key);

    // Point-in-time read: newest version with ts <= as_of. Pass TS_MAX
    // (the default) for "give me the latest value" semantics.
    GetResult get(const std::string& key, Timestamp as_of = TS_MAX) const;

    // Returns every (ts, value) pair ever written for a key, newest first --
    // i.e. the full version history / audit trail for that key.
    std::vector<Entry> history(const std::string& key) const;

    void flush();     // force memtable -> SSTable
    void compact();   // force compaction of L0 files

    Timestamp now() const { return clock_.load(); }
    EngineStats stats() const;

private:
    Timestamp nextTs() { return ++clock_; }
    void maybeFlush();
    void maybeCompact();
    std::string newSSTablePath();

    std::string data_dir_;
    EngineOptions opts_;
    std::atomic<Timestamp> clock_{0};

    std::unique_ptr<WriteAheadLog> wal_;
    std::unique_ptr<SkipList> memtable_;
    std::vector<SSTable> sstables_; // index 0 = oldest, back() = newest
    uint64_t next_sstable_id_ = 0;
    uint64_t flush_count_ = 0;
    uint64_t compaction_count_ = 0;
    mutable std::mutex mu_;
};

} // namespace tkv
