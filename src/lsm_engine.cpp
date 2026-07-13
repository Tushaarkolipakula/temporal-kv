#include "lsm_engine.h"
#include <filesystem>
#include <algorithm>
#include <sstream>

namespace fs = std::filesystem;

namespace tkv {

LSMEngine::LSMEngine(const std::string& data_dir, EngineOptions opts)
    : data_dir_(data_dir), opts_(opts) {
    fs::create_directories(data_dir_);
    memtable_ = std::make_unique<SkipList>();

    // Discover existing SSTables (files are named sstable_<id>.tkv; id order
    // == age order, oldest first) and open them.
    std::vector<std::pair<uint64_t, std::string>> existing;
    for (auto& entry : fs::directory_iterator(data_dir_)) {
        auto fname = entry.path().filename().string();
        if (fname.rfind("sstable_", 0) == 0 && entry.path().extension() == ".tkv") {
            uint64_t id = std::stoull(fname.substr(8));
            existing.push_back({id, entry.path().string()});
        }
    }
    std::sort(existing.begin(), existing.end());
    for (auto& [id, p] : existing) {
        sstables_.push_back(SSTable::open(p));
        next_sstable_id_ = std::max(next_sstable_id_, id + 1);
        clock_.store(std::max(clock_.load(), sstables_.back().maxTs()));
    }

    wal_ = std::make_unique<WriteAheadLog>(data_dir_ + "/wal.log");
    wal_->replay([this](const Entry& e) {
        memtable_->insert(e);
        clock_.store(std::max(clock_.load(), e.ts));
    });
}

void LSMEngine::put(const std::string& key, const std::string& value) {
    std::lock_guard<std::mutex> lock(mu_);
    Timestamp ts = nextTs();
    Entry e(key, ts, value, false);
    wal_->append(e);
    memtable_->insert(e);
    maybeFlush();
}

void LSMEngine::remove(const std::string& key) {
    std::lock_guard<std::mutex> lock(mu_);
    Timestamp ts = nextTs();
    Entry e(key, ts, "", true);
    wal_->append(e);
    memtable_->insert(e);
    maybeFlush();
}

GetResult LSMEngine::get(const std::string& key, Timestamp as_of) const {
    std::lock_guard<std::mutex> lock(mu_);
    // Memtable always holds the newest versions (monotonic clock), so if it
    // has an answer for this as_of, nothing on disk can be newer.
    GetResult r = memtable_->get(key, as_of);
    if (r.found) return r;

    for (auto it = sstables_.rbegin(); it != sstables_.rend(); ++it) {
        GetResult sr = it->get(key, as_of);
        if (sr.found) return sr;
    }
    return GetResult{};
}

std::vector<Entry> LSMEngine::history(const std::string& key) const {
    std::lock_guard<std::mutex> lock(mu_);
    std::vector<Entry> all;
    for (auto& e : memtable_->drain()) {
        if (e.key == key) all.push_back(e);
    }
    for (auto& sst : sstables_) {
        for (auto& e : sst.readAll()) {
            if (e.key == key) all.push_back(e);
        }
    }
    std::sort(all.begin(), all.end(), [](const Entry& a, const Entry& b) {
        return a.ts > b.ts; // newest first
    });
    return all;
}

std::string LSMEngine::newSSTablePath() {
    std::ostringstream oss;
    oss << data_dir_ << "/sstable_" << next_sstable_id_++ << ".tkv";
    return oss.str();
}

void LSMEngine::maybeFlush() {
    if (memtable_->approxBytes() >= opts_.memtable_flush_threshold_bytes) {
        flush();
    }
}

void LSMEngine::flush() {
    if (memtable_->size() == 0) return;
    auto entries = memtable_->drain();
    std::string path = newSSTablePath();
    SSTable::write(path, entries);
    sstables_.push_back(SSTable::open(path));
    memtable_ = std::make_unique<SkipList>();
    wal_->truncate();
    ++flush_count_;
    maybeCompact();
}

void LSMEngine::maybeCompact() {
    if (sstables_.size() >= opts_.l0_compaction_trigger) {
        compact();
    }
}

void LSMEngine::compact() {
    size_t n = std::min(sstables_.size(), opts_.l0_compaction_trigger);
    if (n < 2) return;

    std::vector<Entry> merged;
    std::vector<std::string> old_paths;
    for (size_t i = 0; i < n; ++i) {
        auto entries = sstables_[i].readAll();
        merged.insert(merged.end(), entries.begin(), entries.end());
        old_paths.push_back(sstables_[i].path());
    }
    EntryOrder order;
    std::sort(merged.begin(), merged.end(), order);

    std::string new_path = newSSTablePath();
    SSTable::write(new_path, merged);
    SSTable new_table = SSTable::open(new_path);

    sstables_.erase(sstables_.begin(), sstables_.begin() + n);
    sstables_.insert(sstables_.begin(), new_table);

    for (auto& p : old_paths) fs::remove(p);
    ++compaction_count_;
}

EngineStats LSMEngine::stats() const {
    std::lock_guard<std::mutex> lock(mu_);
    EngineStats s;
    s.memtable_entries = memtable_->size();
    s.sstable_count = sstables_.size();
    s.flush_count = flush_count_;
    s.compaction_count = compaction_count_;
    return s;
}

} // namespace tkv
