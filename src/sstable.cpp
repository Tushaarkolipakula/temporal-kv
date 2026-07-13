#include "sstable.h"
#include "serde.h"
#include <fstream>
#include <sstream>
#include <algorithm>
#include <stdexcept>
#include <cstring>

namespace tkv {

namespace {

struct Footer {
    uint64_t data_size;
    uint64_t index_offset;
    uint64_t index_count;
    uint64_t bloom_offset;
    uint64_t bloom_bits;
    int32_t  bloom_k;
    uint64_t entry_count;
    uint64_t min_ts;
    uint64_t max_ts;
};

} // namespace

void SSTable::write(const std::string& path, const std::vector<Entry>& entries) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) throw std::runtime_error("cannot create SSTable file: " + path);

    std::vector<std::pair<std::string, uint64_t>> sparse_index;
    std::vector<std::string> all_keys;
    all_keys.reserve(entries.size());

    uint64_t offset = 0;
    uint64_t min_ts = TS_MAX, max_ts = 0;
    uint64_t distinct_key_count = 0;
    for (size_t i = 0; i < entries.size(); ++i) {
        bool is_new_key = (i == 0) || (entries[i].key != entries[i - 1].key);
        if (is_new_key) {
            // Only sample at key boundaries -- never in the middle of a
            // multi-version run for the same key, or a lookup could start
            // scanning past that key's newest version.
            if (distinct_key_count % SSTable::INDEX_INTERVAL == 0) {
                sparse_index.emplace_back(entries[i].key, offset);
            }
            ++distinct_key_count;
        }
        std::ostringstream tmp; // measure size cheaply by writing to string stream first
        writeEntryBin(tmp, entries[i]);
        std::string bytes = tmp.str();
        out.write(bytes.data(), bytes.size());
        offset += bytes.size();
        all_keys.push_back(entries[i].key);
        min_ts = std::min(min_ts, entries[i].ts);
        max_ts = std::max(max_ts, entries[i].ts);
    }
    uint64_t data_size = offset;

    // index section
    uint64_t index_offset = data_size;
    for (auto& [key, off] : sparse_index) {
        uint32_t klen = static_cast<uint32_t>(key.size());
        out.write(reinterpret_cast<const char*>(&klen), sizeof(klen));
        out.write(key.data(), klen);
        out.write(reinterpret_cast<const char*>(&off), sizeof(off));
    }

    // bloom section
    BloomFilter bloom = BloomFilter::build(all_keys, 0.01);
    uint64_t bloom_offset = index_offset;
    for (auto& [key, off] : sparse_index) {
        bloom_offset += sizeof(uint32_t) + key.size() + sizeof(uint64_t);
    }
    const auto& bits = bloom.bits();
    uint64_t nbits = bits.size();
    std::vector<uint8_t> packed((nbits + 7) / 8, 0);
    for (uint64_t i = 0; i < nbits; ++i) {
        if (bits[i]) packed[i / 8] |= (1 << (i % 8));
    }
    out.write(reinterpret_cast<const char*>(packed.data()), packed.size());

    Footer footer{};
    footer.data_size = data_size;
    footer.index_offset = index_offset;
    footer.index_count = sparse_index.size();
    footer.bloom_offset = bloom_offset;
    footer.bloom_bits = nbits;
    footer.bloom_k = bloom.numHashes();
    footer.entry_count = entries.size();
    footer.min_ts = min_ts == TS_MAX ? 0 : min_ts;
    footer.max_ts = max_ts;
    out.write(reinterpret_cast<const char*>(&footer), sizeof(footer));
    out.flush();
}

SSTable SSTable::open(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("cannot open SSTable file: " + path);

    Footer footer{};
    in.seekg(-static_cast<std::streamoff>(sizeof(Footer)), std::ios::end);
    in.read(reinterpret_cast<char*>(&footer), sizeof(footer));

    SSTable sst;
    sst.path_ = path;
    sst.entry_count_ = footer.entry_count;
    sst.min_ts_ = footer.min_ts;
    sst.max_ts_ = footer.max_ts;
    sst.data_size_ = footer.data_size;

    // load sparse index
    in.seekg(static_cast<std::streamoff>(footer.index_offset), std::ios::beg);
    sst.index_.reserve(footer.index_count);
    for (uint64_t i = 0; i < footer.index_count; ++i) {
        uint32_t klen;
        in.read(reinterpret_cast<char*>(&klen), sizeof(klen));
        std::string key(klen, '\0');
        in.read(&key[0], klen);
        uint64_t off;
        in.read(reinterpret_cast<char*>(&off), sizeof(off));
        sst.index_.push_back({key, off});
    }

    // load bloom filter
    in.seekg(static_cast<std::streamoff>(footer.bloom_offset), std::ios::beg);
    uint64_t nbits = footer.bloom_bits;
    std::vector<uint8_t> packed((nbits + 7) / 8);
    if (!packed.empty()) in.read(reinterpret_cast<char*>(packed.data()), packed.size());
    std::vector<bool> bits(nbits, false);
    for (uint64_t i = 0; i < nbits; ++i) {
        bits[i] = (packed[i / 8] >> (i % 8)) & 1;
    }
    sst.bloom_ = BloomFilter::fromBits(std::move(bits), footer.bloom_k);

    return sst;
}

GetResult SSTable::get(const std::string& key, Timestamp as_of) const {
    if (!bloom_.mightContain(key)) return GetResult{}; // provably absent, no disk I/O needed

    // Binary search the sparse index for the last index entry <= key.
    uint64_t start_offset = 0;
    {
        int lo = 0, hi = static_cast<int>(index_.size()) - 1, best = -1;
        while (lo <= hi) {
            int mid = (lo + hi) / 2;
            if (index_[mid].key <= key) { best = mid; lo = mid + 1; }
            else hi = mid - 1;
        }
        if (best >= 0) start_offset = index_[best].offset;
    }

    std::ifstream in(path_, std::ios::binary);
    in.seekg(static_cast<std::streamoff>(start_offset), std::ios::beg);

    Entry e;
    while (static_cast<uint64_t>(in.tellg()) < data_size_ && readEntryBin(in, e)) {
        if (e.key > key) break;      // sorted data section: overshot, key not present
        if (e.key < key) continue;   // shouldn't normally happen before reaching key, but safe
        if (e.key == key && e.ts <= as_of) {
            GetResult r;
            r.found = true;
            r.deleted = e.deleted;
            r.value = e.value;
            r.ts = e.ts;
            return r;
        }
        // e.key == key but e.ts > as_of: keep scanning forward (ts descending
        // means later occurrences of the same key have smaller ts).
    }
    return GetResult{};
}

std::vector<Entry> SSTable::readAll() const {
    std::ifstream in(path_, std::ios::binary);
    std::vector<Entry> out;
    out.reserve(entry_count_);
    Entry e;
    // Only the data section holds entries; stop once we've read entry_count_.
    while (out.size() < entry_count_ && readEntryBin(in, e)) {
        out.push_back(e);
    }
    return out;
}

} // namespace tkv
